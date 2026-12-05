#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "rtos.h"
#include "wifi_wpa2.h"
#include "zen_net.h"
#include "zen_net_utils.h"
#include "zen_tcp.h"
#include "zen_net6.h"
#include "zen_mqtt.h"
#include "zen_ws.h"
#include "zen_mdns.h"
#include "zen_httpd.h"
#include "zen_tls_crypto.h"
#include "zen_tls.h"
#include "zen_ble.h"
#include "zen_storage.h"
#include "zen_ota.h"
#include "zen_154.h"

static uint32_t g_test_led_toggles = 0;
void bsp_uart_puts(const char *s) { (void)s; }
void bsp_toggle_led(void) { g_test_led_toggles++; }
uint32_t wifi_drv_free_heap(void) { return 184320U; }

// Access internal kernel state for unit verification
extern volatile tcb_t *current_tcb;
extern volatile tcb_t *next_tcb;
extern volatile rtos_fault_info_t g_fault_info;

static uint32_t stack_t1[256];
static uint32_t stack_t2[256];
static uint32_t stack_t3[256];

static int task1_run_count = 0;
static int task2_run_count = 0;

static void dummy_task1(void *arg) {
    (void)arg;
    task1_run_count++;
}

static void dummy_task2(void *arg) {
    (void)arg;
    task2_run_count++;
}

static void dummy_task3(void *arg) {
    (void)arg;
}

// -------------------------------------------------------------------------
// Test 1: Stack Frame Integrity and Alignment
// -------------------------------------------------------------------------
static void test_stack_frame_integrity(void) {
    printf("[TEST 1] Verifying task stack initialization and alignment...\n");
    rtos_init();

    bool ok = rtos_task_create(dummy_task1, (void *)0xCAFE1234, 5, stack_t1, 256, "T1");
    assert(ok == true);

    // Check stack pointer of created task
    uint32_t *sp = stack_t1 + 256 - 1;
    sp = (uint32_t *)((uintptr_t)sp & ~0x7);
    // Stack frame contains 16 words (8 hardware + 8 software)
    sp -= 16;

    // sp[15] is xPSR (offset 15 from bottom of frame)
    assert((sp[15] & (1UL << 24)) != 0); // Thumb bit set
    assert(sp[14] == (uint32_t)(uintptr_t)dummy_task1); // PC set to task entry
    assert(sp[8] == 0xCAFE1234); // R0 set to argument
    printf("         Stack frame integrity verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 2: Priority Resolution (O(1) Bitmask)
// -------------------------------------------------------------------------
static void test_priority_scheduling(void) {
    printf("[TEST 2] Verifying strict priority preemptive scheduler...\n");
    rtos_init();

    // Create tasks at priority 15, 3, and 8
    rtos_task_create(dummy_task1, NULL, 15, stack_t1, 256, "LowPrio");
    rtos_task_create(dummy_task2, NULL, 3,  stack_t2, 256, "HighPrio");
    rtos_task_create(dummy_task3, NULL, 8,  stack_t3, 256, "MidPrio");

    // Start scheduler
    rtos_start(1000, 1000);

    // The selected task must be priority 3
    assert(current_tcb != NULL);
    assert(current_tcb->current_priority == 3);
    assert(strcmp(current_tcb->name, "HighPrio") == 0);
    printf("         Highest priority task (Priority 3) selected. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 3: Sleep Queue and Wakeup via SysTick
// -------------------------------------------------------------------------
static void test_sleep_and_systick_wakeup(void) {
    printf("[TEST 3] Verifying rtos_delay() and SysTick wakeup...\n");
    rtos_init();

    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "Worker");
    rtos_start(1000, 1000);

    const tcb_t *worker = rtos_get_task_by_id(2); // ID 1 is Idle, ID 2 is Worker
    assert(worker != NULL);
    assert(current_tcb == worker);
    assert(worker->state == TASK_STATE_READY);

    // Task requests 5 ticks delay -> switches to Idle (ID 1) during sleep
    rtos_delay(5);
    assert(worker->state == TASK_STATE_BLOCKED);
    assert(worker->sleep_ticks == 5);
    assert(current_tcb->id == 1); // Idle task running while Worker sleeps

    // Simulate 4 SysTicks -> Worker should still be blocked
    for (int i = 0; i < 4; i++) {
        SysTick_Handler();
        assert(worker->state == TASK_STATE_BLOCKED);
    }

    // 5th tick -> Worker must wake up, become READY, and preempt Idle
    SysTick_Handler();
    assert(worker->state == TASK_STATE_READY);
    assert(current_tcb == worker);
    printf("         Task unblocked and preempted Idle on 5th SysTick. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 4: Mutex Priority Inheritance
// -------------------------------------------------------------------------
static void test_mutex_priority_inheritance(void) {
    printf("[TEST 4] Verifying mutex priority inheritance...\n");
    rtos_init();

    rtos_mutex_t mtx;
    rtos_mutex_init(&mtx);

    rtos_task_create(dummy_task1, NULL, 20, stack_t1, 256, "LowPrio");
    rtos_task_create(dummy_task2, NULL, 2,  stack_t2, 256, "HighPrio");

    tcb_t *low_task  = (tcb_t *)rtos_get_task_by_id(2);
    tcb_t *high_task = (tcb_t *)rtos_get_task_by_id(3);

    // Set LowPrio as current executing task and lock mutex
    current_tcb = low_task;
    bool locked = rtos_mutex_lock(&mtx, 0);
    assert(locked == true);
    assert(mtx.owner == low_task);

    // High priority task (priority 2) arrives and tries to acquire mutex
    current_tcb = high_task;
    rtos_mutex_lock(&mtx, 10);

    // LowPrio task must now have its priority boosted to 2!
    assert(low_task->current_priority == 2);
    printf("         LowPrio task boosted to Priority 2 via Inheritance. [PASS]\n");

    // Unlock as LowPrio -> priority must revert back to 20
    current_tcb = low_task;
    rtos_mutex_unlock(&mtx);
    assert(low_task->current_priority == 20);
    printf("         LowPrio task restored to base priority 20 upon unlock. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 5: Semaphore Wait & Signal
// -------------------------------------------------------------------------
static void test_semaphore_wait_signal(void) {
    printf("[TEST 5] Verifying counting and binary semaphore...\n");
    rtos_init();

    rtos_sem_t sem;
    rtos_sem_init(&sem, 1, 1);

    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "SemWorker");
    rtos_start(1000, 1000);

    assert(rtos_sem_wait(&sem, 0) == true);
    assert(sem.count == 0);

    // Signaling should restore token
    rtos_sem_signal(&sem);
    assert(sem.count == 1);
    printf("         Semaphore operations verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 6: Stack Canary High-Watermark & Overflow Detection
// -------------------------------------------------------------------------
static void test_stack_watermark_and_overflow(void) {
    printf("[TEST 6] Verifying stack canary watermark & overflow detector...\n");
    rtos_init();

    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "StackTask");
    // Task ID 1 is Idle, Task ID 2 is StackTask
    uint32_t free_words = rtos_task_stack_free_words(2);
    // 256 total words minus ~17 words for initial aligned Cortex-M4 frame = 238..240 free words
    assert(free_words >= 238 && free_words <= 240);
    assert(rtos_check_stack_overflow() == 0);

    // Simulate stack corruption at bottom canary of StackTask
    stack_t1[0] = 0xBADCAFE0U;
    uint32_t corrupted_id = rtos_check_stack_overflow();
    assert(corrupted_id == 2);
    printf("         Stack watermark (%u/256 words free) & overflow detection verified. [PASS]\n",
           free_words);
}

// -------------------------------------------------------------------------
// Test 7: Runtime Profiling Statistics & CPU Load Calculation
// -------------------------------------------------------------------------
static void test_runtime_stats_and_cpu_load(void) {
    printf("[TEST 7] Verifying runtime task stats and CPU load percentage...\n");
    rtos_init();

    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "ActiveWorker");
    rtos_start(1000, 1000);

    // Run ActiveWorker for 6 ticks
    for (int i = 0; i < 6; i++) {
        SysTick_Handler();
    }

    // Delay ActiveWorker for 4 ticks -> Idle task runs for 4 ticks
    rtos_delay(4);
    for (int i = 0; i < 4; i++) {
        SysTick_Handler();
    }

    rtos_stats_t stats;
    rtos_get_stats(&stats);
    assert(stats.uptime_ticks == 10);
    assert(stats.idle_ticks == 4);
    assert(stats.cpu_load_percent == 60); // 6 active ticks / 10 total ticks = 60%
    assert(stats.total_ctx_switches >= 3);
    printf("         CPU load (60%%), uptime (10 ticks), CtxSw (%u) verified. [PASS]\n",
           stats.total_ctx_switches);
}

// -------------------------------------------------------------------------
// Test 8: Circular Trace Ring Buffer & Fault/Assertion Analyzer
// -------------------------------------------------------------------------
static void test_trace_buffer_and_fault_capture(void) {
    printf("[TEST 8] Verifying circular trace ring buffer & fault capture...\n");
    rtos_init();

    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "TraceTask");
    rtos_start(1000, 1000);

    const rtos_trace_event_t *trace_buf = NULL;
    uint32_t head = 0;
    uint32_t count = rtos_trace_get_events(&trace_buf, &head);
    assert(trace_buf != NULL);
    assert(count >= 3); // Idle create, TraceTask create, initial task switch

    // Simulate a Cortex-M4 exception frame on stack and invoke fault analyzer
    uint32_t fake_frame[8] = {
        0x11111111, // R0
        0x22222222, // R1
        0x33333333, // R2
        0x44444444, // R3
        0x55555555, // R12
        0x08000185, // LR
        0x080002A4, // PC (Faulting instruction address)
        0x01000000  // xPSR
    };
    rtos_fault_capture(fake_frame);
    assert(g_fault_info.active == 1);
    assert(g_fault_info.pc == 0x080002A4);
    assert(g_fault_info.lr == 0x08000185);
    assert(g_fault_info.offending_task_id == 2);

    // Test RTOS_ASSERT capture
    RTOS_ASSERT(1 == 0);
    assert(g_fault_info.assert_line > 0);
    assert(g_fault_info.assert_file != NULL);
    printf("         Trace ring buffer (%u events) & Fault/Assert analyzer verified. [PASS]\n",
           count);
}

// -------------------------------------------------------------------------
// Test 9: Inter-Thread Message Queue (FIFO & Blocking Wakeup)
// -------------------------------------------------------------------------
static void test_message_queue_ipc(void) {
    printf("[TEST 9] Verifying bounded message queue (rtos_queue_t) IPC...\n");
    rtos_init();

    uint32_t qbuf[4];
    rtos_queue_t q;
    rtos_queue_init(&q, qbuf, 4);

    rtos_task_create(dummy_task1, NULL, 10, stack_t1, 256, "Producer");
    rtos_task_create(dummy_task2, NULL, 5,  stack_t2, 256, "Consumer");
    rtos_start(1000, 1000);

    // Send 3 messages in FIFO order
    assert(rtos_queue_send(&q, 101, 0) == true);
    assert(rtos_queue_send(&q, 202, 0) == true);
    assert(rtos_queue_send(&q, 303, 0) == true);
    assert(rtos_queue_count(&q) == 3);

    uint32_t msg = 0;
    assert(rtos_queue_recv(&q, &msg, 0) == true && msg == 101);
    assert(rtos_queue_recv(&q, &msg, 0) == true && msg == 202);
    assert(rtos_queue_recv(&q, &msg, 0) == true && msg == 303);
    assert(rtos_queue_count(&q) == 0);
    printf("         FIFO ordering & semaphore-backed queue count verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 10: Non-Blocking Poll (timeout=0) vs RTOS_WAIT_FOREVER
// -------------------------------------------------------------------------
static void test_sem_and_mutex_timeouts(void) {
    printf("[TEST 10] Verifying non-blocking timeout=0 vs RTOS_WAIT_FOREVER...\n");
    rtos_init();

    rtos_sem_t sem;
    rtos_sem_init(&sem, 0, 1);
    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "T10");
    rtos_start(1000, 1000);

    // timeout=0 on empty semaphore must fail immediately without blocking
    assert(rtos_sem_wait(&sem, 0) == false);
    assert(current_tcb->state == TASK_STATE_READY);

    // Non-blocking mutex try-lock when held by another task must return false
    rtos_mutex_t mtx;
    rtos_mutex_init(&mtx);
    rtos_task_create(dummy_task2, NULL, 6, stack_t2, 256, "T10b");
    tcb_t *t1 = (tcb_t *)rtos_get_task_by_id(2);
    tcb_t *t2 = (tcb_t *)rtos_get_task_by_id(3);
    current_tcb = t1;
    assert(rtos_mutex_lock(&mtx, 0) == true);
    current_tcb = t2;
    assert(rtos_mutex_lock(&mtx, 0) == false);
    assert(t2->state == TASK_STATE_READY);
    printf("          Non-blocking sem/mutex try-lock verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 11: Shared-Priority Round-Robin & Task Deletion Slot Reuse
// -------------------------------------------------------------------------
static void test_round_robin_and_task_delete(void) {
    printf("[TEST 11] Verifying equal-priority round-robin & rtos_task_delete()...\n");
    rtos_init();

    tcb_t *a = rtos_task_create_ex(dummy_task1, NULL, 5, stack_t1, 256, "RR_A");
    tcb_t *b = rtos_task_create_ex(dummy_task2, NULL, 5, stack_t2, 256, "RR_B");
    assert(a != NULL && b != NULL);
    rtos_start(1000, 1000);
    assert(current_tcb == a);

    // Yielding at equal priority must rotate to RR_B, then back to RR_A
    rtos_yield();
    assert(current_tcb == b);
    rtos_yield();
    assert(current_tcb == a);

    // Deleting RR_B frees its slot for reuse
    uint32_t old_id = b->id;
    rtos_task_delete(b);
    assert(b->state == TASK_STATE_UNUSED);
    tcb_t *c = rtos_task_create_ex(dummy_task3, NULL, 5, stack_t3, 256, "RR_C");
    assert(c != NULL && c->id == old_id);
    printf("          Round-robin rotation & TCB slot reuse verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 12: Software Timers (One-Shot & Periodic) + ISR Semaphore Signal
// -------------------------------------------------------------------------
static uint32_t g_tmr_oneshot_hits = 0;
static uint32_t g_tmr_periodic_hits = 0;

static void cb_oneshot(void *arg) {
    (void)arg;
    g_tmr_oneshot_hits++;
}

static void cb_periodic(void *arg) {
    (void)arg;
    g_tmr_periodic_hits++;
}

static void test_software_timers_and_isr_sem(void) {
    printf("[TEST 12] Verifying software timers & rtos_sem_signal_from_isr()...\n");
    rtos_init();
    g_tmr_oneshot_hits = 0;
    g_tmr_periodic_hits = 0;

    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "TmrTask");
    rtos_start(1000, 1000);

    rtos_timer_t t1, t2;
    rtos_timer_init(&t1, cb_oneshot, NULL);
    rtos_timer_init(&t2, cb_periodic, NULL);
    rtos_timer_start(&t1, 3, false);
    rtos_timer_start(&t2, 2, true);

    for (int i = 0; i < 6; i++) {
        SysTick_Handler();
    }
    assert(g_tmr_oneshot_hits == 1);
    assert(g_tmr_periodic_hits == 3);
    rtos_timer_stop(&t2);
    SysTick_Handler();
    SysTick_Handler();
    assert(g_tmr_periodic_hits == 3);

    rtos_sem_t sem;
    rtos_sem_init(&sem, 0, 2);
    bool woken = false;
    rtos_sem_signal_from_isr(&sem, &woken);
    assert(sem.count == 1 && woken == false);
    printf("          One-shot/periodic timers & ISR sem verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 13: WPA2-PSK Crypto (IEEE 802.11i PBKDF2-SHA1 & RFC 3394 AES Unwrap)
// -------------------------------------------------------------------------
static void test_wpa2_crypto_vectors(void) {
    printf("[TEST 13] Verifying IEEE 802.11i PBKDF2-SHA1 & RFC 3394 AES-128 Unwrap...\n");

    // Official IEEE 802.11i-2004 Annex H.4 test vector: passphrase="password", SSID="IEEE"
    static const uint8_t expected_pmk[32] = {
        0xf4, 0x2c, 0x6f, 0xc5, 0x2d, 0xf0, 0xeb, 0xef,
        0x9e, 0xbb, 0x4b, 0x90, 0xb3, 0x8a, 0x5f, 0x90,
        0x2e, 0x83, 0xfe, 0x1b, 0x13, 0x5a, 0x70, 0xe2,
        0x3a, 0xed, 0x76, 0x2e, 0x97, 0x10, 0xa1, 0x2e
    };
    uint8_t pmk[32];
    wpa2_pbkdf2_sha1("password", (const uint8_t *)"IEEE", 4, 4096, pmk, 32);
    assert(memcmp(pmk, expected_pmk, 32) == 0);

    // Official RFC 3394 Section 4.1 (128-bit KEK, 128-bit Key Data)
    static const uint8_t kek[16] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F
    };
    static const uint8_t cipher[24] = {
        0x1F, 0xA6, 0x8B, 0x0A, 0x81, 0x12, 0xB4, 0x47,
        0xAE, 0xF3, 0x4B, 0xD8, 0xFB, 0x5A, 0x7B, 0x82,
        0x9D, 0x3E, 0x86, 0x23, 0x71, 0xD2, 0xCF, 0xE5
    };
    static const uint8_t expected_plain[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF
    };
    uint8_t plain[16];
    assert(wpa2_aes_unwrap(kek, 2, cipher, plain) == 0);
    assert(memcmp(plain, expected_plain, 16) == 0);

    // Corrupted ciphertext must fail integrity check (IV != 0xA6..A6)
    uint8_t bad_cipher[24];
    memcpy(bad_cipher, cipher, 24);
    bad_cipher[0] ^= 0x01;
    assert(wpa2_aes_unwrap(kek, 2, bad_cipher, plain) != 0);

    // PRF-384 determinism check
    uint8_t ptk1[48], ptk2[48];
    uint8_t seed[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    wpa2_prf_384(pmk, "Pairwise key expansion", seed, sizeof(seed), ptk1);
    wpa2_prf_384(pmk, "Pairwise key expansion", seed, sizeof(seed), ptk2);
    assert(memcmp(ptk1, ptk2, 48) == 0);

    printf("          PBKDF2-SHA1 (IEEE 802.11i), AES-128 Unwrap (RFC 3394) & PRF-384 verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 14 & 15: ZenNet Micro-IPv4 Stack (ARP, DHCPv4, ICMPv4, UDP)
// -------------------------------------------------------------------------
static uint8_t  g_mock_tx_buf[1518];
static uint16_t g_mock_tx_len = 0;
static uint32_t g_mock_tx_cnt = 0;

static int32_t mock_eth_tx(const uint8_t *frame, uint16_t len) {
    if (len > sizeof(g_mock_tx_buf)) return -1;
    memcpy(g_mock_tx_buf, frame, len);
    g_mock_tx_len = len;
    g_mock_tx_cnt++;
    return 0;
}

static void build_mock_ipv4_udp(uint8_t *out, uint16_t *out_len,
                                const uint8_t src_mac[6], const uint8_t dst_mac[6],
                                uint32_t src_ip, uint32_t dst_ip,
                                uint16_t src_port, uint16_t dst_port,
                                const uint8_t *payload, uint16_t plen) {
    uint16_t udp_len = (uint16_t)(8 + plen);
    uint16_t ip_len  = (uint16_t)(20 + udp_len);
    memset(out, 0, 14 + ip_len);
    memcpy(out + 0, dst_mac, 6);
    memcpy(out + 6, src_mac, 6);
    out[12] = 0x08; out[13] = 0x00;

    uint8_t *ip = out + 14;
    ip[0] = 0x45;
    ip[2] = (uint8_t)(ip_len >> 8); ip[3] = (uint8_t)(ip_len & 0xFF);
    ip[8] = 64; ip[9] = 17;
    ip[12] = (uint8_t)(src_ip >> 24); ip[13] = (uint8_t)(src_ip >> 16);
    ip[14] = (uint8_t)(src_ip >> 8);  ip[15] = (uint8_t)(src_ip);
    ip[16] = (uint8_t)(dst_ip >> 24); ip[17] = (uint8_t)(dst_ip >> 16);
    ip[18] = (uint8_t)(dst_ip >> 8);  ip[19] = (uint8_t)(dst_ip);
    uint16_t csum = zen_inet_checksum(ip, 20);
    ip[10] = (uint8_t)(csum >> 8); ip[11] = (uint8_t)(csum & 0xFF);

    uint8_t *udp = ip + 20;
    udp[0] = (uint8_t)(src_port >> 8); udp[1] = (uint8_t)(src_port);
    udp[2] = (uint8_t)(dst_port >> 8); udp[3] = (uint8_t)(dst_port);
    udp[4] = (uint8_t)(udp_len >> 8);  udp[5] = (uint8_t)(udp_len);
    memcpy(udp + 8, payload, plen);
    *out_len = (uint16_t)(14 + ip_len);
}

static void test_zen_net_arp_and_dhcp(void) {
    printf("[TEST 14] Verifying ZenNet IPv4 helpers, ARP reply & DHCPv4 handshake...\n");
    rtos_init();
    rtos_task_create(dummy_task1, NULL, 5, stack_t1, 256, "NetTask");
    rtos_start(1000, 1000);

    // 1. IPv4 parse & format + RFC 1071 checksum
    uint32_t ip = 0;
    assert(zen_ip4_parse("192.168.1.142", &ip) && ip == 0xC0A8018EU);
    assert(!zen_ip4_parse("999.1.2.3", &ip));
    char ip_str[16];
    zen_ip4_format(0xC0A8018EU, ip_str, sizeof(ip_str));
    assert(strcmp(ip_str, "192.168.1.142") == 0);

    // 2. Init ZenNet & trigger link-up -> must emit DHCPDISCOVER
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };
    g_mock_tx_cnt = 0;
    zen_net_init(sta_mac, (void *)mock_eth_tx);
    zen_net_set_link(true);
    assert(zen_net_get_dhcp_state() == ZEN_DHCP_SELECTING);
    assert(g_mock_tx_cnt == 2); // IPv6 Router Solicitation + DHCPDISCOVER
    assert(g_mock_tx_len >= 14 + 20 + 8 + 240);
    // Extract DHCP XID from transmitted DISCOVER
    uint32_t xid = ((uint32_t)g_mock_tx_buf[46] << 24) | ((uint32_t)g_mock_tx_buf[47] << 16) |
                   ((uint32_t)g_mock_tx_buf[48] << 8)  | (uint32_t)g_mock_tx_buf[49];

    // 3. Inject DHCPOFFER (192.168.1.142 from server 192.168.1.1)
    uint8_t dhcp[300];
    memset(dhcp, 0, sizeof(dhcp));
    dhcp[0] = 2; dhcp[1] = 1; dhcp[2] = 6;
    dhcp[4] = (uint8_t)(xid >> 24); dhcp[5] = (uint8_t)(xid >> 16);
    dhcp[6] = (uint8_t)(xid >> 8);  dhcp[7] = (uint8_t)(xid);
    dhcp[16] = 192; dhcp[17] = 168; dhcp[18] = 1; dhcp[19] = 142; // yiaddr
    memcpy(dhcp + 28, sta_mac, 6);
    dhcp[236] = 99; dhcp[237] = 130; dhcp[238] = 83; dhcp[239] = 99;
    uint8_t opts_offer[] = {
        53, 1, 2,                          // DHCPOFFER
        54, 4, 192, 168, 1, 1,             // Server ID
        1,  4, 255, 255, 255, 0,           // Netmask
        3,  4, 192, 168, 1, 1,             // Gateway
        6,  4, 8, 8, 8, 8,                 // DNS
        51, 4, 0, 0, 0x0E, 0x10,           // Lease 3600s
        255
    };
    memcpy(dhcp + 240, opts_offer, sizeof(opts_offer));
    uint8_t frame[512];
    uint16_t flen = 0;
    build_mock_ipv4_udp(frame, &flen, gw_mac, sta_mac, 0xC0A80101U, 0xFFFFFFFFU, 67, 68, dhcp, sizeof(dhcp));
    zen_net_rx_frame(frame, flen);
    assert(zen_net_get_dhcp_state() == ZEN_DHCP_REQUESTING);
    assert(g_mock_tx_cnt == 3); // Sent DHCPREQUEST

    // 4. Inject DHCPACK -> must bind IP/Mask/GW/DNS and send ARP probe for GW
    dhcp[242] = 5; // DHCPACK
    build_mock_ipv4_udp(frame, &flen, gw_mac, sta_mac, 0xC0A80101U, 0xFFFFFFFFU, 67, 68, dhcp, sizeof(dhcp));
    zen_net_rx_frame(frame, flen);
    assert(zen_net_get_dhcp_state() == ZEN_DHCP_BOUND);
    assert(zen_net_is_up());
    assert(zen_net_get_ip() == 0xC0A8018EU);
    assert(zen_net_get_netmask() == 0xFFFFFF00U);
    assert(zen_net_get_gateway() == 0xC0A80101U);
    assert(zen_net_get_dns() == 0x08080808U);

    // 5. Inject ARP Request for our IP (192.168.1.142) -> must transmit ARP Reply
    uint8_t arp_req[42];
    memset(arp_req, 0, sizeof(arp_req));
    memset(arp_req, 0xFF, 6);
    memcpy(arp_req + 6, gw_mac, 6);
    arp_req[12] = 0x08; arp_req[13] = 0x06;
    arp_req[15] = 1; arp_req[16] = 0x08; arp_req[18] = 6; arp_req[19] = 4; arp_req[21] = 1;
    memcpy(arp_req + 22, gw_mac, 6);
    arp_req[28] = 192; arp_req[29] = 168; arp_req[30] = 1; arp_req[31] = 1;
    arp_req[38] = 192; arp_req[39] = 168; arp_req[40] = 1; arp_req[41] = 142;
    uint32_t prev_tx = g_mock_tx_cnt;
    zen_net_rx_frame(arp_req, sizeof(arp_req));
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(g_mock_tx_buf[12] == 0x08 && g_mock_tx_buf[13] == 0x06);
    assert(g_mock_tx_buf[21] == 2); // ARP Reply
    assert(memcmp(g_mock_tx_buf + 22, sta_mac, 6) == 0);

    printf("          IPv4 parse/format, DHCPv4 4-step bind & ARP reply verified. [PASS]\n");
}

static void test_zen_net_icmp_and_udp(void) {
    printf("[TEST 15] Verifying ZenNet ICMPv4 echo reply & UDP socket API...\n");
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    // 1. Inbound ICMPv4 Echo Request from 192.168.1.1 -> must send ICMP Echo Reply (type=0)
    uint8_t frame[128];
    memset(frame, 0, sizeof(frame));
    memcpy(frame + 0, sta_mac, 6);
    memcpy(frame + 6, gw_mac, 6);
    frame[12] = 0x08; frame[13] = 0x00;
    uint8_t *ip = frame + 14;
    ip[0] = 0x45; ip[3] = 20 + 12; ip[8] = 64; ip[9] = 1;
    ip[12] = 192; ip[13] = 168; ip[14] = 1; ip[15] = 1;
    ip[16] = 192; ip[17] = 168; ip[18] = 1; ip[19] = 142;
    uint16_t ip_csum = zen_inet_checksum(ip, 20);
    ip[10] = (uint8_t)(ip_csum >> 8); ip[11] = (uint8_t)(ip_csum & 0xFF);
    uint8_t *icmp = ip + 20;
    icmp[0] = 8; icmp[4] = 0x12; icmp[5] = 0x34; icmp[6] = 0x00; icmp[7] = 0x01;
    memcpy(icmp + 8, "PING", 4);
    uint16_t ic_csum = zen_inet_checksum(icmp, 12);
    icmp[2] = (uint8_t)(ic_csum >> 8); icmp[3] = (uint8_t)(ic_csum & 0xFF);

    uint32_t prev_tx = g_mock_tx_cnt;
    zen_net_rx_frame(frame, 14 + 20 + 12);
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(g_mock_tx_buf[23] == 1);  // IP proto ICMP
    assert(g_mock_tx_buf[34] == 0);  // ICMP Echo Reply
    assert(memcmp(g_mock_tx_buf + 42, "PING", 4) == 0);

    // 2. UDP bind + inbound datagram + recvfrom + sendto
    int32_t slot = zen_udp_bind(9000);
    assert(slot >= 0 && zen_udp_slot_port(slot) == 9000);
    const char *msg = "Hello-ZenNet";
    uint16_t flen = 0;
    build_mock_ipv4_udp(frame, &flen, gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        5555, 9000, (const uint8_t *)msg, (uint16_t)strlen(msg));
    zen_net_rx_frame(frame, flen);

    uint8_t rx_buf[64];
    uint32_t src_ip = 0;
    uint16_t src_port = 0;
    int32_t n = zen_udp_recvfrom(slot, rx_buf, sizeof(rx_buf), &src_ip, &src_port, 10);
    assert(n == (int32_t)strlen(msg));
    assert(src_ip == 0xC0A80101U && src_port == 5555);
    assert(memcmp(rx_buf, msg, (size_t)n) == 0);

    prev_tx = g_mock_tx_cnt;
    assert(zen_udp_sendto(9000, 0xC0A80101U, 5555, (const uint8_t *)"ACK", 3) == 0);
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(g_mock_tx_buf[23] == 17); // IP proto UDP
    zen_udp_unbind(slot);

    zen_net_stats_t st;
    zen_net_get_stats(&st);
    assert(st.arp_rx >= 1 && st.icmp_rx >= 1 && st.icmp_tx >= 1 && st.udp_rx >= 3 && st.checksum_drops == 0);

    printf("          ICMPv4 Echo Reply & 4-slot UDP bind/recvfrom/sendto verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 16: ZenNet Phase 3 Utilities (DNS RFC 1035 & SNTP UTC Formatting)
// -------------------------------------------------------------------------
static void test_zen_net_utils_dns_and_sntp(void) {
    printf("[TEST 16] Verifying ZenNet DNS query/response & SNTP UTC formatter...\n");

    // 1. Build RFC 1035 DNS A-record query for "pool.ntp.org"
    uint8_t q[128];
    size_t qlen = zen_dns_build_query("pool.ntp.org", 0x1234, q, sizeof(q));
    assert(qlen == 12 + 14 + 4);
    assert(q[0] == 0x12 && q[1] == 0x34);
    assert(q[12] == 4 && memcmp(q + 13, "pool", 4) == 0);
    assert(q[17] == 3 && memcmp(q + 18, "ntp", 3) == 0);
    assert(q[21] == 3 && memcmp(q + 22, "org", 3) == 0);
    assert(q[25] == 0);

    // 2. Build mock DNS response with compressed pointer (0xC0 0x0C) -> 162.159.200.1
    uint8_t resp[128];
    memcpy(resp, q, qlen);
    resp[2] = 0x81; resp[3] = 0x80; // QR=1, RD=1, RA=1, RCODE=0
    resp[6] = 0x00; resp[7] = 0x01; // ANCOUNT=1
    uint8_t ans[16] = {
        0xC0, 0x0C,             // Name pointer to offset 12
        0x00, 0x01,             // TYPE = A
        0x00, 0x01,             // CLASS = IN
        0x00, 0x00, 0x00, 0x3C, // TTL = 60s
        0x00, 0x04,             // RDLENGTH = 4
        162, 159, 200, 1        // 162.159.200.1
    };
    memcpy(resp + qlen, ans, sizeof(ans));
    uint32_t resolved_ip = 0;
    assert(zen_dns_parse_response(resp, qlen + sizeof(ans), 0x1234, &resolved_ip));
    assert(resolved_ip == 0xA29FC801U);
    assert(!zen_dns_parse_response(resp, qlen + sizeof(ans), 0x9999, &resolved_ip));

    // 3. Civil UTC timestamp formatter verification (known Unix epochs)
    char ts[32];
    zen_time_format_utc(0U, ts, sizeof(ts));
    assert(strcmp(ts, "1970-01-01 00:00:00 UTC") == 0);
    zen_time_format_utc(1709164800U, ts, sizeof(ts)); // 2024-02-29 00:00:00 UTC (leap day!)
    assert(strcmp(ts, "2024-02-29 00:00:00 UTC") == 0);

    // 4. Syslog config & send check (while ZenNet is up from Test 14/15)
    zen_syslog_config(0xC0A80101U, 514);
    assert(zen_syslog_is_enabled() && zen_syslog_get_port() == 514);
    assert(zen_syslog_send("Phase3-OK") == 0);
    zen_syslog_config(0, 514);
    assert(!zen_syslog_is_enabled());

    printf("          DNS RFC 1035, SNTP UTC leap-year formatter & UDP syslog verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 17: ZenTCP Phase 4 (3-Way Handshake, Send/ACK, Recv, FIN EOF)
// -------------------------------------------------------------------------
static uint16_t tcp_test_csum(uint32_t src_ip, uint32_t dst_ip, const uint8_t *seg, size_t len) {
    uint32_t sum = ((src_ip >> 16) & 0xFFFFU) + (src_ip & 0xFFFFU) +
                   ((dst_ip >> 16) & 0xFFFFU) + (dst_ip & 0xFFFFU) + 6U + (uint32_t)len;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)seg[i] << 8) | seg[i + 1];
    }
    if (len & 1U) sum += (uint32_t)seg[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFU);
}

static void inject_mock_tcp(const uint8_t src_mac[6], const uint8_t dst_mac[6],
                            uint32_t src_ip, uint32_t dst_ip,
                            uint16_t src_port, uint16_t dst_port,
                            uint32_t seq, uint32_t ack, uint8_t flags,
                            const uint8_t *data, uint16_t dlen) {
    uint8_t frame[256];
    uint16_t tcp_len = (uint16_t)(20 + dlen);
    uint16_t ip_len  = (uint16_t)(20 + tcp_len);
    memset(frame, 0, 14 + ip_len);
    memcpy(frame + 0, dst_mac, 6);
    memcpy(frame + 6, src_mac, 6);
    frame[12] = 0x08; frame[13] = 0x00;

    uint8_t *ip = frame + 14;
    ip[0] = 0x45; ip[2] = (uint8_t)(ip_len >> 8); ip[3] = (uint8_t)(ip_len);
    ip[8] = 64; ip[9] = 6;
    ip[12] = (uint8_t)(src_ip >> 24); ip[13] = (uint8_t)(src_ip >> 16);
    ip[14] = (uint8_t)(src_ip >> 8);  ip[15] = (uint8_t)(src_ip);
    ip[16] = (uint8_t)(dst_ip >> 24); ip[17] = (uint8_t)(dst_ip >> 16);
    ip[18] = (uint8_t)(dst_ip >> 8);  ip[19] = (uint8_t)(dst_ip);
    uint16_t ipcs = zen_inet_checksum(ip, 20);
    ip[10] = (uint8_t)(ipcs >> 8); ip[11] = (uint8_t)(ipcs);

    uint8_t *tcp = ip + 20;
    tcp[0] = (uint8_t)(src_port >> 8); tcp[1] = (uint8_t)(src_port);
    tcp[2] = (uint8_t)(dst_port >> 8); tcp[3] = (uint8_t)(dst_port);
    tcp[4] = (uint8_t)(seq >> 24); tcp[5] = (uint8_t)(seq >> 16);
    tcp[6] = (uint8_t)(seq >> 8);  tcp[7] = (uint8_t)(seq);
    tcp[8] = (uint8_t)(ack >> 24); tcp[9] = (uint8_t)(ack >> 16);
    tcp[10] = (uint8_t)(ack >> 8); tcp[11] = (uint8_t)(ack);
    tcp[12] = 0x50; // 20B header
    tcp[13] = flags;
    tcp[14] = 0x10; tcp[15] = 0x00; // Window 4096
    if (dlen > 0 && data) memcpy(tcp + 20, data, dlen);
    uint16_t tcs = tcp_test_csum(src_ip, dst_ip, tcp, tcp_len);
    tcp[16] = (uint8_t)(tcs >> 8); tcp[17] = (uint8_t)(tcs);

    zen_net_rx_frame(frame, (uint16_t)(14 + ip_len));
}

// Loopback TX interceptor that simulates a remote HTTP/TCP server on 192.168.1.1:80
static int32_t mock_tcp_server_tx(const uint8_t *frame, uint16_t len) {
    mock_eth_tx(frame, len);
    if (len < 14 + 20 + 20 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) {
        return 0;
    }
    const uint8_t *tcp = frame + 34;
    uint16_t cli_port = (uint16_t)((tcp[0] << 8) | tcp[1]);
    uint16_t srv_port = (uint16_t)((tcp[2] << 8) | tcp[3]);
    uint32_t cli_seq  = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
                        ((uint32_t)tcp[6] << 8)  | tcp[7];
    uint8_t  flags    = tcp[13];
    size_t   hdr_len  = (size_t)((tcp[12] >> 4) & 0x0FU) * 4U;
    size_t   ip_len   = (size_t)((frame[16] << 8) | frame[17]);
    size_t   dlen     = (ip_len > 20U + hdr_len) ? (ip_len - 20U - hdr_len) : 0U;

    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    if ((flags & 0x02U) && !(flags & 0x10U)) {
        // SYN -> reply SYN+ACK (server ISN = 0x50000000)
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, 0x50000000U, cli_seq + 1U, 0x12U, NULL, 0);
    } else if (dlen > 0) {
        // Data PSH+ACK -> ACK client data, then send HTTP 200 OK + FIN
        const char *resp = "HTTP/1.1 200 OK\r\n\r\nZenTCP";
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, 0x50000001U, cli_seq + (uint32_t)dlen,
                        0x19U, (const uint8_t *)resp, (uint16_t)strlen(resp));
    }
    return 0;
}

static void test_zen_tcp_and_http(void) {
    printf("[TEST 17] Verifying ZenTCP 3-way handshake, data transfer, FIN & HTTP GET...\n");
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    zen_net_init(sta_mac, (void *)mock_tcp_server_tx);
    zen_net_set_static(0xC0A8018EU, 0xFFFFFF00U, 0xC0A80101U, 0xC0A80101U);
    zen_net_set_link(true);

    // Seed ARP cache for 192.168.1.1 via gratuitous ARP reply
    uint8_t arp_rep[42];
    memset(arp_rep, 0, sizeof(arp_rep));
    memcpy(arp_rep + 0, sta_mac, 6);
    memcpy(arp_rep + 6, gw_mac, 6);
    arp_rep[12] = 0x08; arp_rep[13] = 0x06;
    arp_rep[15] = 1; arp_rep[16] = 0x08; arp_rep[18] = 6; arp_rep[19] = 4; arp_rep[21] = 2;
    memcpy(arp_rep + 22, gw_mac, 6);
    arp_rep[28] = 192; arp_rep[29] = 168; arp_rep[30] = 1; arp_rep[31] = 1;
    zen_net_rx_frame(arp_rep, sizeof(arp_rep));

    // Full HTTP/1.1 GET over ZenTCP against mock loopback server
    uint8_t http_out[128];
    int32_t n = zen_http_get("192.168.1.1", 80, "/", http_out, sizeof(http_out), 100);
    assert(n == (int32_t)strlen("HTTP/1.1 200 OK\r\n\r\nZenTCP"));
    assert(strcmp((char *)http_out, "HTTP/1.1 200 OK\r\n\r\nZenTCP") == 0);
    assert(zen_tcp_slot_state(0) == ZEN_TCP_CLOSED);

    printf("          ZenTCP 3-way handshake, PSH+ACK, FIN EOF & HTTP/1.1 GET verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 18: ZenNet6 Phase 5 IPv6 (Parse/Format, SLAAC RA, NDP NS->NA, Ping6, AAAA)
// -------------------------------------------------------------------------
static uint16_t icmp6_test_csum(const uint8_t src[16], const uint8_t dst[16],
                                const uint8_t *icmp6, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < 16; i += 2) {
        sum += ((uint32_t)src[i] << 8) | src[i + 1];
        sum += ((uint32_t)dst[i] << 8) | dst[i + 1];
    }
    sum += (uint32_t)len + 58U;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)icmp6[i] << 8) | icmp6[i + 1];
    }
    if (len & 1U) sum += (uint32_t)icmp6[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFU);
}

static void inject_mock_icmp6(const uint8_t src_mac[6], const uint8_t dst_mac[6],
                              const uint8_t src_ip[16], const uint8_t dst_ip[16],
                              uint8_t hlim, const uint8_t *icmp6_in, uint16_t ilen) {
    uint8_t frame[256];
    memset(frame, 0, 14 + 40 + ilen);
    memcpy(frame + 0, dst_mac, 6);
    memcpy(frame + 6, src_mac, 6);
    frame[12] = 0x86; frame[13] = 0xDD;
    uint8_t *ip6 = frame + 14;
    ip6[0] = 0x60;
    ip6[4] = (uint8_t)(ilen >> 8); ip6[5] = (uint8_t)(ilen);
    ip6[6] = 58; ip6[7] = hlim;
    memcpy(ip6 + 8,  src_ip, 16);
    memcpy(ip6 + 24, dst_ip, 16);
    memcpy(ip6 + 40, icmp6_in, ilen);
    ip6[42] = 0; ip6[43] = 0;
    uint16_t cs = icmp6_test_csum(src_ip, dst_ip, ip6 + 40, ilen);
    ip6[42] = (uint8_t)(cs >> 8); ip6[43] = (uint8_t)(cs);
    zen_net_rx_frame(frame, (uint16_t)(14 + 40 + ilen));
}

static void test_zen_net6_ipv6_slaac_ndp_and_ping6(void) {
    printf("[TEST 18] Verifying ZenNet6 IPv6 SLAAC, NDP, ICMPv6 ping6 & DNS AAAA...\n");

    // 1. RFC 5952 parse & format
    uint8_t addr[16];
    char str[40];
    assert(zen_ip6_parse("2607:fea8:f49a:ad00::217c", addr));
    zen_ip6_format(addr, str, sizeof(str));
    assert(strcmp(str, "2607:fea8:f49a:ad00::217c") == 0);
    assert(zen_ip6_parse("fe80::424c:caff:fe53:a2a4", addr));
    zen_ip6_format(addr, str, sizeof(str));
    assert(strcmp(str, "fe80::424c:caff:fe53:a2a4") == 0);

    // 2. Init & verify EUI-64 Link-Local address from MAC 40:4C:CA:53:A2:A4
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t rtr_mac[6] = { 0xD4, 0x6C, 0x6D, 0xA5, 0xD0, 0xCC };
    static const uint8_t mcast_all[6] = { 0x33, 0x33, 0x00, 0x00, 0x00, 0x01 };
    zen_net_init(sta_mac, (void *)mock_eth_tx);
    zen_net_set_link(true);
    assert(zen_net6_has_link_local());
    uint8_t ll[16];
    zen_net6_get_link_local(ll);
    zen_ip6_format(ll, str, sizeof(str));
    assert(strcmp(str, "fe80::424c:caff:fe53:a2a4") == 0);

    // 3. Inject Router Advertisement (Type 134) with 2607:fea8:f49a:ad00::/64 prefix
    uint8_t rtr_ll[16], ff02_1[16];
    assert(zen_ip6_parse("fe80::1", rtr_ll));
    assert(zen_ip6_parse("ff02::1", ff02_1));
    uint8_t ra[16 + 8 + 32];
    memset(ra, 0, sizeof(ra));
    ra[0] = 134; ra[4] = 64; ra[6] = 0x07; ra[7] = 0x08; // Router Lifetime = 1800s
    // Option 1: Source Link-Layer Addr
    ra[16] = 1; ra[17] = 1; memcpy(ra + 18, rtr_mac, 6);
    // Option 3: Prefix Info (64-bit, Autonomous=0x40, On-Link=0x80)
    ra[24] = 3; ra[25] = 4; ra[26] = 64; ra[27] = 0xC0;
    uint8_t pfx[8] = { 0x26, 0x07, 0xfe, 0xa8, 0xf4, 0x9a, 0xad, 0x00 };
    memcpy(ra + 40, pfx, 8);
    inject_mock_icmp6(rtr_mac, mcast_all, rtr_ll, ff02_1, 255, ra, sizeof(ra));
    assert(zen_net6_has_global() && zen_net6_has_gateway());
    uint8_t glob[16];
    zen_net6_get_global(glob);
    zen_ip6_format(glob, str, sizeof(str));
    assert(strcmp(str, "2607:fea8:f49a:ad00:424c:caff:fe53:a2a4") == 0);

    // 4. Inject Neighbor Solicitation (135) for our Global IPv6 -> must reply NA (136)
    uint8_t ns[24];
    memset(ns, 0, sizeof(ns));
    ns[0] = 135;
    memcpy(ns + 8, glob, 16);
    uint32_t prev_tx = g_mock_tx_cnt;
    inject_mock_icmp6(rtr_mac, sta_mac, rtr_ll, glob, 255, ns, sizeof(ns));
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(g_mock_tx_buf[12] == 0x86 && g_mock_tx_buf[13] == 0xDD);
    assert(g_mock_tx_buf[54] == 136); // Neighbor Advertisement

    // 5. Inject ICMPv6 Echo Request (128) -> must reply Echo Reply (129)
    uint8_t echo[12] = { 128, 0, 0, 0, 0x12, 0x34, 0x00, 0x01, 'I', 'P', 'V', '6' };
    prev_tx = g_mock_tx_cnt;
    inject_mock_icmp6(rtr_mac, sta_mac, rtr_ll, glob, 64, echo, sizeof(echo));
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(g_mock_tx_buf[54] == 129); // ICMPv6 Echo Reply
    assert(memcmp(g_mock_tx_buf + 62, "IPV6", 4) == 0);

    // 6. DNS AAAA (TYPE=28) query build & response parsing
    uint8_t q[128], resp[160];
    size_t qlen = zen_dns_build_query_type("google.com", 28, 0xBEEF, q, sizeof(q));
    assert(qlen > 12 && q[qlen - 3] == 28);
    memcpy(resp, q, qlen);
    resp[2] = 0x81; resp[3] = 0x80; resp[7] = 1;
    uint8_t aaaa_ans[28] = {
        0xC0, 0x0C, 0x00, 28, 0x00, 0x01, 0, 0, 0, 60, 0x00, 16,
        0x26, 0x07, 0xf8, 0xb0, 0x40, 0x0b, 0x08, 0x02,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x0e
    };
    memcpy(resp + qlen, aaaa_ans, sizeof(aaaa_ans));
    uint8_t g_ip6[16];
    assert(zen_dns_parse_aaaa(resp, qlen + sizeof(aaaa_ans), 0xBEEF, g_ip6));
    zen_ip6_format(g_ip6, str, sizeof(str));
    assert(strcmp(str, "2607:f8b0:400b:802::200e") == 0);

    printf("          IPv6 RFC 5952, SLAAC RA, NDP NS->NA, ICMPv6 Echo & DNS AAAA verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 19: ZenMQTT Phase 6.1 (MQTT v3.1.1 Codec, Wildcards & Loopback Broker)
// -------------------------------------------------------------------------
static uint32_t g_mock_mqtt_srv_seq = 0x60000001U;
static int      g_mock_mqtt_puback_seen = 0;
static int      g_mock_mqtt_cb_count = 0;
static char     g_mock_mqtt_last_topic[64];
static char     g_mock_mqtt_last_payload[64];

static void test_mqtt_on_msg(const char *topic, const uint8_t *payload, uint16_t len) {
    g_mock_mqtt_cb_count++;
    snprintf(g_mock_mqtt_last_topic, sizeof(g_mock_mqtt_last_topic), "%s", topic);
    size_t n = (len < sizeof(g_mock_mqtt_last_payload) - 1) ? len : sizeof(g_mock_mqtt_last_payload) - 1;
    memcpy(g_mock_mqtt_last_payload, payload, n);
    g_mock_mqtt_last_payload[n] = '\0';
}

static int32_t mock_mqtt_broker_tx(const uint8_t *frame, uint16_t len) {
    mock_eth_tx(frame, len);
    if (len < 14 + 20 + 20 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) {
        return 0;
    }
    const uint8_t *tcp = frame + 34;
    uint16_t cli_port = (uint16_t)((tcp[0] << 8) | tcp[1]);
    uint16_t srv_port = (uint16_t)((tcp[2] << 8) | tcp[3]);
    uint32_t cli_seq  = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
                        ((uint32_t)tcp[6] << 8)  | tcp[7];
    uint8_t  flags    = tcp[13];
    size_t   hdr_len  = (size_t)((tcp[12] >> 4) & 0x0FU) * 4U;
    size_t   ip_len   = (size_t)((frame[16] << 8) | frame[17]);
    size_t   dlen     = (ip_len > 20U + hdr_len) ? (ip_len - 20U - hdr_len) : 0U;

    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    if ((flags & 0x02U) && !(flags & 0x10U)) {
        g_mock_mqtt_srv_seq = 0x60000001U;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, 0x60000000U, cli_seq + 1U, 0x12U, NULL, 0);
        return 0;
    }
    if (dlen == 0) {
        return 0;
    }

    const uint8_t *mp = tcp + hdr_len;
    uint8_t ptype = (uint8_t)((mp[0] >> 4) & 0x0FU);
    uint8_t resp[128];
    uint16_t rlen = 0;

    if (ptype == ZEN_MQTT_PKT_CONNECT) {
        resp[0] = 0x20; resp[1] = 0x02; resp[2] = 0x00; resp[3] = 0x00; // CONNACK OK
        rlen = 4;
    } else if (ptype == ZEN_MQTT_PKT_PUBLISH) {
        uint8_t qos = (uint8_t)((mp[0] >> 1) & 0x03U);
        if (qos == 1) {
            uint32_t rl = 0;
            int32_t rln = zen_mqtt_decode_len(mp + 1, dlen - 1, &rl);
            size_t off = 1 + (size_t)rln;
            uint16_t tlen = (uint16_t)((mp[off] << 8) | mp[off + 1]);
            uint16_t pid  = (uint16_t)((mp[off + 2 + tlen] << 8) | mp[off + 3 + tlen]);
            resp[0] = 0x40; resp[1] = 0x02; resp[2] = (uint8_t)(pid >> 8); resp[3] = (uint8_t)pid;
            rlen = 4;
        } else {
            // ACK client TCP segment without MQTT reply
            inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                            srv_port, cli_port, g_mock_mqtt_srv_seq, cli_seq + (uint32_t)dlen,
                            0x10U, NULL, 0);
            return 0;
        }
    } else if (ptype == ZEN_MQTT_PKT_SUBSCRIBE) {
        uint32_t rl = 0;
        int32_t rln = zen_mqtt_decode_len(mp + 1, dlen - 1, &rl);
        size_t off = 1 + (size_t)rln;
        uint16_t pid = (uint16_t)((mp[off] << 8) | mp[off + 1]);
        // SUBACK + immediate QoS 1 PUBLISH from broker on "zenrtos/cmd/led" -> "green"
        resp[0] = 0x90; resp[1] = 0x03; resp[2] = (uint8_t)(pid >> 8); resp[3] = (uint8_t)pid; resp[4] = 0x01;
        size_t pub_len = zen_mqtt_build_publish(resp + 5, sizeof(resp) - 5,
                                                "zenrtos/cmd/led", (const uint8_t *)"green", 5, 1, false, 0x0042);
        rlen = (uint16_t)(5 + pub_len);
    } else if (ptype == ZEN_MQTT_PKT_PUBACK) {
        g_mock_mqtt_puback_seen++;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_mqtt_srv_seq, cli_seq + (uint32_t)dlen,
                        0x10U, NULL, 0);
        return 0;
    } else if (ptype == ZEN_MQTT_PKT_PINGREQ) {
        resp[0] = 0xD0; resp[1] = 0x00; // PINGRESP
        rlen = 2;
    } else if (ptype == ZEN_MQTT_PKT_DISCONNECT) {
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_mqtt_srv_seq, cli_seq + (uint32_t)dlen,
                        0x11U, NULL, 0);
        return 0;
    }

    if (rlen > 0) {
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_mqtt_srv_seq, cli_seq + (uint32_t)dlen,
                        0x18U, resp, rlen);
        g_mock_mqtt_srv_seq += rlen;
    }
    return 0;
}

static void test_zen_mqtt_v311(void) {
    printf("[TEST 19] Verifying ZenMQTT v3.1.1 codec, wildcards & loopback session...\n");

    // 1. Remaining Length codec (1..4 bytes + malformed)
    uint8_t enc[4];
    uint32_t dec_val = 0;
    static const uint32_t lens[] = { 0, 127, 128, 16383, 16384, 2097151, 2097152, 268435455 };
    static const size_t   exp_n[] = { 1, 1, 2, 2, 3, 3, 4, 4 };
    for (size_t i = 0; i < 8; i++) {
        size_t n = zen_mqtt_encode_len(lens[i], enc);
        assert(n == exp_n[i]);
        int32_t dn = zen_mqtt_decode_len(enc, n, &dec_val);
        assert(dn == (int32_t)n && dec_val == lens[i]);
    }
    uint8_t bad_rl[4] = { 0xFF, 0xFF, 0xFF, 0x80 };
    assert(zen_mqtt_decode_len(bad_rl, 4, &dec_val) == -1);

    // 2. Topic wildcard matching ('+' and '#', plus '$SYS' exclusion)
    assert(zen_mqtt_topic_match("zenrtos/telemetry", "zenrtos/telemetry"));
    assert(!zen_mqtt_topic_match("zenrtos/telemetry", "zenrtos/status"));
    assert(zen_mqtt_topic_match("zenrtos/+/temp", "zenrtos/c6/temp"));
    assert(!zen_mqtt_topic_match("zenrtos/+/temp", "zenrtos/c6/sub/temp"));
    assert(zen_mqtt_topic_match("zenrtos/cmd/#", "zenrtos/cmd/led"));
    assert(zen_mqtt_topic_match("zenrtos/cmd/#", "zenrtos/cmd/led/rgb"));
    assert(zen_mqtt_topic_match("zenrtos/cmd/#", "zenrtos/cmd"));
    assert(!zen_mqtt_topic_match("#", "$SYS/broker/clients"));
    assert(!zen_mqtt_topic_match("+/broker", "$SYS/broker"));
    assert(zen_mqtt_topic_match("$SYS/#", "$SYS/broker/clients"));

    // 3. CONNECT packet wire layout verification (with user/pass)
    uint8_t pkt[128];
    size_t clen = zen_mqtt_build_connect(pkt, sizeof(pkt), "c6", "u", "p", 60);
    assert(clen > 12 && pkt[0] == 0x10 && memcmp(pkt + 4, "MQTT", 4) == 0);
    assert(pkt[8] == 0x04 && pkt[9] == 0xC2 && pkt[10] == 0x00 && pkt[11] == 60);

    // 4. End-to-end MQTT session over ZenTCP loopback mock broker
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };
    zen_net_init(sta_mac, (void *)mock_mqtt_broker_tx);
    zen_net_set_static(0xC0A8018EU, 0xFFFFFF00U, 0xC0A80101U, 0xC0A80101U);
    zen_net_set_link(true);

    // Seed ARP cache for 192.168.1.1
    uint8_t arp_rep[42];
    memset(arp_rep, 0, sizeof(arp_rep));
    memcpy(arp_rep + 0, sta_mac, 6);
    memcpy(arp_rep + 6, gw_mac, 6);
    arp_rep[12] = 0x08; arp_rep[13] = 0x06;
    arp_rep[15] = 1; arp_rep[16] = 0x08; arp_rep[18] = 6; arp_rep[19] = 4; arp_rep[21] = 2;
    memcpy(arp_rep + 22, gw_mac, 6);
    arp_rep[28] = 192; arp_rep[29] = 168; arp_rep[30] = 1; arp_rep[31] = 1;
    zen_net_rx_frame(arp_rep, sizeof(arp_rep));

    g_mock_mqtt_puback_seen = 0;
    g_mock_mqtt_cb_count = 0;
    zen_mqtt_set_callback((void *)test_mqtt_on_msg);

    assert(zen_mqtt_connect("192.168.1.1", 1883, "zenrtos-c6", NULL, NULL, 60, 200) == 0);
    assert(zen_mqtt_is_connected());
    assert(zen_mqtt_publish("zenrtos/telemetry", (const uint8_t *)"{\"t\":26}", 8, 0, false, 200) == 0);
    assert(zen_mqtt_publish("zenrtos/telemetry", (const uint8_t *)"{\"t\":27}", 8, 1, false, 200) == 0);
    assert(zen_mqtt_subscribe("zenrtos/cmd/#", 1, 200) == 0);
    // Poll must receive broker's QoS 1 PUBLISH, invoke callback, and auto-send PUBACK
    assert(zen_mqtt_poll(200) == 1);
    assert(g_mock_mqtt_cb_count == 1);
    assert(strcmp(g_mock_mqtt_last_topic, "zenrtos/cmd/led") == 0);
    assert(strcmp(g_mock_mqtt_last_payload, "green") == 0);
    assert(g_mock_mqtt_puback_seen == 1);
    assert(zen_mqtt_ping(200) == 0);
    zen_mqtt_disconnect();
    assert(!zen_mqtt_is_connected());

    printf("          MQTT v3.1.1 codec, wildcards, QoS 0/1, SUB/PUBACK & PING verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 20: ZenWS Phase 6.2 (RFC 6455 Accept Vector, Masking & Loopback Echo)
// -------------------------------------------------------------------------
static uint32_t g_mock_ws_srv_seq = 0x70000001U;
static int      g_mock_ws_upgraded = 0;
static int      g_mock_ws_pong_seen = 0;

static int32_t mock_ws_server_tx(const uint8_t *frame, uint16_t len) {
    mock_eth_tx(frame, len);
    if (len < 14 + 20 + 20 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) {
        return 0;
    }
    const uint8_t *tcp = frame + 34;
    uint16_t cli_port = (uint16_t)((tcp[0] << 8) | tcp[1]);
    uint16_t srv_port = (uint16_t)((tcp[2] << 8) | tcp[3]);
    uint32_t cli_seq  = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
                        ((uint32_t)tcp[6] << 8)  | tcp[7];
    uint8_t  flags    = tcp[13];
    size_t   hdr_len  = (size_t)((tcp[12] >> 4) & 0x0FU) * 4U;
    size_t   ip_len   = (size_t)((frame[16] << 8) | frame[17]);
    size_t   dlen     = (ip_len > 20U + hdr_len) ? (ip_len - 20U - hdr_len) : 0U;

    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    if ((flags & 0x02U) && !(flags & 0x10U)) {
        g_mock_ws_srv_seq = 0x70000001U;
        g_mock_ws_upgraded = 0;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, 0x70000000U, cli_seq + 1U, 0x12U, NULL, 0);
        return 0;
    }
    if (dlen == 0) {
        return 0;
    }

    const uint8_t *data = tcp + hdr_len;
    if (!g_mock_ws_upgraded) {
        // Parse Sec-WebSocket-Key from HTTP Upgrade request and respond with HTTP 101
        const char *key_hdr = strstr((const char *)data, "Sec-WebSocket-Key: ");
        assert(key_hdr != NULL);
        char sec_key[32];
        memcpy(sec_key, key_hdr + 19, 24);
        sec_key[24] = '\0';
        char accept[32];
        assert(zen_ws_compute_accept(sec_key, accept, sizeof(accept)));

        char resp[192];
        int rlen = snprintf(resp, sizeof(resp),
                            "HTTP/1.1 101 Switching Protocols\r\n"
                            "Upgrade: websocket\r\n"
                            "Connection: Upgrade\r\n"
                            "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
        g_mock_ws_upgraded = 1;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_ws_srv_seq, cli_seq + (uint32_t)dlen,
                        0x18U, (const uint8_t *)resp, (uint16_t)rlen);
        g_mock_ws_srv_seq += (uint32_t)rlen;
        return 0;
    }

    // Parse client masked WebSocket frame
    uint8_t op = 0;
    uint8_t plain[128];
    uint16_t plen = 0;
    int32_t consumed = zen_ws_parse_frame(data, dlen, &op, plain, sizeof(plain), &plen);
    assert(consumed > 0);
    assert((data[1] & 0x80U) != 0); // RFC 6455 §5.3: client->server frames MUST be masked

    if (op == ZEN_WS_OP_TEXT) {
        // Reply with a server Ping ("hi") followed by unmasked Text echo
        uint8_t out[160];
        size_t pos = 0;
        out[pos++] = 0x89; out[pos++] = 2; out[pos++] = 'h'; out[pos++] = 'i';
        out[pos++] = 0x81; out[pos++] = (uint8_t)plen;
        memcpy(out + pos, plain, plen);
        pos += plen;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_ws_srv_seq, cli_seq + (uint32_t)dlen,
                        0x18U, out, (uint16_t)pos);
        g_mock_ws_srv_seq += (uint32_t)pos;
    } else if (op == ZEN_WS_OP_PONG) {
        if (plen == 2 && memcmp(plain, "hi", 2) == 0) {
            g_mock_ws_pong_seen++;
        }
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_ws_srv_seq, cli_seq + (uint32_t)dlen,
                        0x10U, NULL, 0);
    } else if (op == ZEN_WS_OP_CLOSE) {
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_mock_ws_srv_seq, cli_seq + (uint32_t)dlen,
                        0x11U, NULL, 0);
    }
    return 0;
}

static void test_zen_ws_rfc6455(void) {
    printf("[TEST 20] Verifying ZenWS RFC 6455 Accept vector, masking & loopback echo...\n");

    // 1. Official RFC 6455 §4.2.2 Sec-WebSocket-Accept test vector
    char accept[32];
    assert(zen_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==", accept, sizeof(accept)));
    assert(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);

    // 2. Masked frame encode & decode round-trip (7-bit & 16-bit extended length)
    uint8_t mkey[4] = { 0x37, 0xFA, 0x21, 0x3D };
    uint8_t wire[256], decoded[256];
    uint8_t op = 0;
    uint16_t dlen = 0;

    size_t f1 = zen_ws_build_frame(wire, sizeof(wire), ZEN_WS_OP_TEXT, (const uint8_t *)"Hello", 5, mkey);
    assert(f1 == 2 + 4 + 5 && wire[0] == 0x81 && wire[1] == 0x85);
    assert(zen_ws_parse_frame(wire, f1, &op, decoded, sizeof(decoded), &dlen) == (int32_t)f1);
    assert(op == ZEN_WS_OP_TEXT && dlen == 5 && memcmp(decoded, "Hello", 5) == 0);

    uint8_t big_in[200];
    for (size_t i = 0; i < sizeof(big_in); i++) big_in[i] = (uint8_t)(i & 0xFFU);
    size_t f2 = zen_ws_build_frame(wire, sizeof(wire), ZEN_WS_OP_BIN, big_in, 200, mkey);
    assert(f2 == 4 + 4 + 200 && wire[0] == 0x82 && wire[1] == (0x80 | 126));
    assert(zen_ws_parse_frame(wire, f2, &op, decoded, sizeof(decoded), &dlen) == (int32_t)f2);
    assert(op == ZEN_WS_OP_BIN && dlen == 200 && memcmp(decoded, big_in, 200) == 0);

    // 3. End-to-end WebSocket session over ZenTCP loopback mock server
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };
    zen_net_init(sta_mac, (void *)mock_ws_server_tx);
    zen_net_set_static(0xC0A8018EU, 0xFFFFFF00U, 0xC0A80101U, 0xC0A80101U);
    zen_net_set_link(true);

    // Seed ARP cache for 192.168.1.1
    uint8_t arp_rep[42];
    memset(arp_rep, 0, sizeof(arp_rep));
    memcpy(arp_rep + 0, sta_mac, 6);
    memcpy(arp_rep + 6, gw_mac, 6);
    arp_rep[12] = 0x08; arp_rep[13] = 0x06;
    arp_rep[15] = 1; arp_rep[16] = 0x08; arp_rep[18] = 6; arp_rep[19] = 4; arp_rep[21] = 2;
    memcpy(arp_rep + 22, gw_mac, 6);
    arp_rep[28] = 192; arp_rep[29] = 168; arp_rep[30] = 1; arp_rep[31] = 1;
    zen_net_rx_frame(arp_rep, sizeof(arp_rep));

    g_mock_ws_pong_seen = 0;
    assert(zen_ws_connect("192.168.1.1", 80, "/ws", 200) == 0);
    assert(zen_ws_is_connected());
    assert(zen_ws_send_text("Hello-ZenWS!", 200) == 12);

    uint8_t rx_buf[64];
    int32_t rn = zen_ws_recv(&op, rx_buf, sizeof(rx_buf) - 1, 200);
    assert(rn == 12 && op == ZEN_WS_OP_TEXT);
    rx_buf[rn] = '\0';
    assert(strcmp((char *)rx_buf, "Hello-ZenWS!") == 0);
    assert(g_mock_ws_pong_seen == 1); // Auto-Pong verified!
    zen_ws_close();
    assert(!zen_ws_is_connected());

    printf("          RFC 6455 Accept vector, masked framing, auto-Pong & echo verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 21: ZenMDNS Phase 7 (RFC 6762 Responder, DNS-SD & .local Resolution)
// -------------------------------------------------------------------------
static int32_t mock_mdns_peer_tx(const uint8_t *frame, uint16_t len) {
    mock_eth_tx(frame, len);
    // Intercept outbound mDNS query on 224.0.0.251:5353 for "mypc.local" -> reply 192.168.1.50
    if (len < 14 + 20 + 8 + 12 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 17) {
        return 0;
    }
    uint16_t dst_port = (uint16_t)((frame[36] << 8) | frame[37]);
    if (dst_port != 5353) {
        return 0;
    }
    const uint8_t *dns = frame + 42;
    if ((dns[2] & 0x80U) != 0) {
        return 0; // Ignore responses
    }
    // Check if query contains "mypc" label
    if (len > 42 + 17 && dns[12] == 4 && memcmp(dns + 13, "mypc", 4) == 0) {
        static const uint8_t peer_mac[6] = { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33 };
        static const uint8_t mcast_mac[6] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };
        uint8_t resp[64];
        memset(resp, 0, sizeof(resp));
        resp[2] = 0x84; resp[3] = 0x00; // QR=1, AA=1
        resp[7] = 1;                    // ANCOUNT=1
        uint8_t rr[] = {
            4, 'm', 'y', 'p', 'c', 5, 'l', 'o', 'c', 'a', 'l', 0,
            0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, 192, 168, 1, 50
        };
        memcpy(resp + 12, rr, sizeof(rr));
        uint8_t f[160];
        uint16_t flen = 0;
        build_mock_ipv4_udp(f, &flen, peer_mac, mcast_mac, 0xC0A80132U, ZEN_MDNS_MCAST_IP,
                            5353, 5353, resp, (uint16_t)(12 + sizeof(rr)));
        zen_net_rx_frame(f, flen);
    }
    return 0;
}

static void test_zen_mdns_rfc6762(void) {
    printf("[TEST 21] Verifying ZenMDNS RFC 6762 responder, DNS-SD & .local resolver...\n");

    assert(zen_mdns_is_local_name("zenrtos.local"));
    assert(zen_mdns_is_local_name("MYPC.LOCAL."));
    assert(!zen_mdns_is_local_name("google.com"));
    assert(!zen_mdns_is_local_name(".local"));

    static const uint8_t sta_mac[6]   = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t peer_mac[6]  = { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33 };
    static const uint8_t mcast_mac[6] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };

    zen_net_init(sta_mac, (void *)mock_mdns_peer_tx);
    zen_net_set_static(0xC0A8018EU, 0xFFFFFF00U, 0xC0A80101U, 0xC0A80101U);
    zen_net_set_link(true);
    zen_mdns_set_hostname("zenrtos");
    assert(strcmp(zen_mdns_get_hostname(), "zenrtos.local") == 0);

    // 1. Inject inbound mDNS A query for "zenrtos.local" on 224.0.0.251:5353
    uint8_t qpkt[64];
    size_t qlen = zen_dns_build_query("zenrtos.local", 0, qpkt, sizeof(qpkt));
    uint8_t frame[160];
    uint16_t flen = 0;
    build_mock_ipv4_udp(frame, &flen, peer_mac, mcast_mac, 0xC0A80132U, ZEN_MDNS_MCAST_IP,
                        5353, 5353, qpkt, (uint16_t)qlen);
    uint32_t prev_tx = g_mock_tx_cnt;
    zen_net_rx_frame(frame, flen);
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(memcmp(g_mock_tx_buf + 0, mcast_mac, 6) == 0);  // RFC 1112 multicast MAC
    assert(g_mock_tx_buf[22] == 255);                      // RFC 6762 TTL=255
    assert(g_mock_tx_buf[44] == 0x84);                     // QR=1, AA=1
    assert(g_mock_tx_buf[g_mock_tx_len - 4] == 192 && g_mock_tx_buf[g_mock_tx_len - 1] == 142);
    assert(zen_mdns_get_rx_queries() == 1 && zen_mdns_get_tx_responses() == 1);

    // 2. Inject DNS-SD PTR query for "_http._tcp.local"
    qlen = zen_dns_build_query_type("_http._tcp.local", 12, 0, qpkt, sizeof(qpkt));
    build_mock_ipv4_udp(frame, &flen, peer_mac, mcast_mac, 0xC0A80132U, ZEN_MDNS_MCAST_IP,
                        5353, 5353, qpkt, (uint16_t)qlen);
    prev_tx = g_mock_tx_cnt;
    zen_net_rx_frame(frame, flen);
    assert(g_mock_tx_cnt == prev_tx + 1);
    assert(g_mock_tx_buf[44] == 0x84);

    // 3. Outbound .local resolution transparently routed via zen_dns_resolve()
    uint32_t resolved = 0;
    assert(zen_dns_resolve("mypc.local", &resolved, 200));
    assert(resolved == 0xC0A80132U); // 192.168.1.50

    // 4. Self lookup fast-path
    resolved = 0;
    assert(zen_dns_resolve("zenrtos.local", &resolved, 200));
    assert(resolved == 0xC0A8018EU);

    printf("          mDNS multicast MAC, TTL=255, A/DNS-SD replies & .local resolve verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 22: ZenHTTPD Phase 8 (TCP Passive LISTEN/ACCEPT, HTTP API & WS Server)
// -------------------------------------------------------------------------
static uint8_t  g_httpd_cap_buf[2048];
static size_t   g_httpd_cap_len = 0;
static uint32_t g_httpd_cli_seq = 0x20000001U;

static int32_t mock_httpd_client_tx(const uint8_t *frame, uint16_t len) {
    mock_eth_tx(frame, len);
    if (len < 14 + 20 + 20 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) {
        return 0;
    }
    const uint8_t *tcp = frame + 34;
    uint16_t srv_port = (uint16_t)((tcp[0] << 8) | tcp[1]);
    uint16_t cli_port = (uint16_t)((tcp[2] << 8) | tcp[3]);
    uint32_t srv_seq  = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
                        ((uint32_t)tcp[6] << 8)  | tcp[7];
    uint8_t  flags    = tcp[13];
    size_t   hdr_len  = (size_t)((tcp[12] >> 4) & 0x0FU) * 4U;
    size_t   ip_len   = (size_t)((frame[16] << 8) | frame[17]);
    size_t   dlen     = (ip_len > 20U + hdr_len) ? (ip_len - 20U - hdr_len) : 0U;

    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    // Capture server TCP payload and ACK server segments so zen_tcp_send() completes synchronously
    if (dlen > 0) {
        size_t take = (g_httpd_cap_len + dlen < sizeof(g_httpd_cap_buf)) ? dlen : (sizeof(g_httpd_cap_buf) - 1 - g_httpd_cap_len);
        memcpy(g_httpd_cap_buf + g_httpd_cap_len, tcp + hdr_len, take);
        g_httpd_cap_len += take;
        g_httpd_cap_buf[g_httpd_cap_len] = '\0';
        // If server just sent an unmasked WS Text frame (0x81), reply with FIN+ACK to end WS loop cleanly
        uint8_t ack_flags = (tcp[hdr_len] == 0x81U) ? 0x11U : 0x10U;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        cli_port, srv_port, g_httpd_cli_seq, srv_seq + (uint32_t)dlen,
                        ack_flags, NULL, 0);
        if (ack_flags & 0x01U) {
            g_httpd_cli_seq++;
        }
    }
    return 0;
}

static int32_t open_mock_passive_conn(int32_t lslot, uint16_t cli_port, const char *req) {
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };
    g_httpd_cap_len = 0;
    g_httpd_cap_buf[0] = '\0';
    g_httpd_cli_seq = 0x20000000U;

    // 1. Client SYN -> server replies SYN+ACK
    inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                    cli_port, 80, g_httpd_cli_seq, 0, 0x02U, NULL, 0);
    const uint8_t *sa = g_mock_tx_buf + 34;
    assert((sa[13] & 0x12U) == 0x12U); // SYN+ACK
    uint32_t srv_isn = ((uint32_t)sa[4] << 24) | ((uint32_t)sa[5] << 16) |
                       ((uint32_t)sa[6] << 8)  | sa[7];
    g_httpd_cli_seq++;

    // 2. Client ACK piggybacking HTTP request
    uint16_t rlen = (uint16_t)strlen(req);
    inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                    cli_port, 80, g_httpd_cli_seq, srv_isn + 1U, 0x18U,
                    (const uint8_t *)req, rlen);
    g_httpd_cli_seq += rlen;

    int32_t cslot = zen_tcp_accept(lslot, 50);
    assert(cslot >= 0);
    return cslot;
}

static void test_zen_httpd_and_ws_server(void) {
    printf("[TEST 22] Verifying ZenTCP passive LISTEN/ACCEPT, HTTP API & WS server...\n");
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    zen_net_init(sta_mac, (void *)mock_httpd_client_tx);
    zen_net_set_static(0xC0A8018EU, 0xFFFFFF00U, 0xC0A80101U, 0xC0A80101U);
    zen_net_set_link(true);

    // Seed ARP cache for 192.168.1.1
    uint8_t arp_rep[42];
    memset(arp_rep, 0, sizeof(arp_rep));
    memcpy(arp_rep + 0, sta_mac, 6);
    memcpy(arp_rep + 6, gw_mac, 6);
    arp_rep[12] = 0x08; arp_rep[13] = 0x06;
    arp_rep[15] = 1; arp_rep[16] = 0x08; arp_rep[18] = 6; arp_rep[19] = 4; arp_rep[21] = 2;
    memcpy(arp_rep + 22, gw_mac, 6);
    arp_rep[28] = 192; arp_rep[29] = 168; arp_rep[30] = 1; arp_rep[31] = 1;
    zen_net_rx_frame(arp_rep, sizeof(arp_rep));

    int32_t lslot = zen_tcp_listen(80);
    assert(lslot >= 0 && zen_tcp_slot_state(lslot) == ZEN_TCP_LISTEN);

    // 1. GET /api/status -> HTTP 200 JSON containing ZenRTOS & zenrtos.local
    int32_t c1 = open_mock_passive_conn(lslot, 41001, "GET /api/status HTTP/1.1\r\nHost: zenrtos.local\r\n\r\n");
    zen_httpd_handle_conn(c1);
    assert(strstr((char *)g_httpd_cap_buf, "HTTP/1.1 200 OK") != NULL);
    assert(strstr((char *)g_httpd_cap_buf, "\"rtos\":\"ZenRTOS\"") != NULL);
    assert(strstr((char *)g_httpd_cap_buf, "\"hostname\":\"zenrtos.local\"") != NULL);

    // 2. POST /api/led -> toggles LED and returns JSON ok
    g_test_led_toggles = 0;
    int32_t c2 = open_mock_passive_conn(lslot, 41002, "POST /api/led HTTP/1.1\r\nHost: zenrtos.local\r\n\r\n");
    zen_httpd_handle_conn(c2);
    assert(g_test_led_toggles == 1);
    assert(strstr((char *)g_httpd_cap_buf, "\"ok\":true") != NULL);

    // 3. GET /ws -> HTTP 101 Switching Protocols + RFC 6455 Accept + initial JSON WS frame
    int32_t c3 = open_mock_passive_conn(
        lslot, 41003,
        "GET /ws HTTP/1.1\r\nHost: zenrtos.local\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
    zen_httpd_handle_conn(c3);
    assert(strstr((char *)g_httpd_cap_buf, "HTTP/1.1 101 Switching Protocols") != NULL);
    assert(strstr((char *)g_httpd_cap_buf, "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != NULL);
    const char *ws_start = strstr((char *)g_httpd_cap_buf, "\r\n\r\n");
    assert(ws_start != NULL);
    const uint8_t *ws_frame = (const uint8_t *)(ws_start + 4);
    assert(ws_frame[0] == 0x81); // Unmasked server Text frame pushed after 101!
    assert(zen_httpd_get_ws_count() >= 1);

    // 4. POST /api/ota -> streams valid 80-byte 0xE9 firmware image into Slot B
    uint8_t ota_req[256];
    const char *ota_hdr = "POST /api/ota HTTP/1.1\r\nHost: zenrtos.local\r\nContent-Length: 80\r\n\r\n";
    size_t hlen = strlen(ota_hdr);
    memcpy(ota_req, ota_hdr, hlen);
    memset(ota_req + hlen, 0x5A, 80);
    ota_req[hlen + 0] = 0xE9U;
    ota_req[hlen + 1] = 2U;
    ota_req[hlen + 4] = 0x74U; ota_req[hlen + 5] = 0x03U; ota_req[hlen + 6] = 0x10U; ota_req[hlen + 7] = 0x40U;
    static const uint8_t sta_mac2[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac2[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };
    g_httpd_cap_len = 0;
    g_httpd_cap_buf[0] = '\0';
    g_httpd_cli_seq = 0x21000000U;
    inject_mock_tcp(gw_mac2, sta_mac2, 0xC0A80101U, 0xC0A8018EU,
                    41004, 80, g_httpd_cli_seq, 0, 0x02U, NULL, 0);
    const uint8_t *sa4 = g_mock_tx_buf + 34;
    uint32_t srv_isn4 = ((uint32_t)sa4[4] << 24) | ((uint32_t)sa4[5] << 16) |
                        ((uint32_t)sa4[6] << 8)  | sa4[7];
    g_httpd_cli_seq++;
    inject_mock_tcp(gw_mac2, sta_mac2, 0xC0A80101U, 0xC0A8018EU,
                    41004, 80, g_httpd_cli_seq, srv_isn4 + 1U, 0x18U,
                    ota_req, (uint16_t)(hlen + 80));
    int32_t c4 = zen_tcp_accept(lslot, 50);
    assert(c4 >= 0);
    zen_httpd_handle_conn(c4);
    assert(strstr((char *)g_httpd_cap_buf, "HTTP/1.1 200 OK") != NULL);
    assert(strstr((char *)g_httpd_cap_buf, "\"staged\":true,\"size\":80") != NULL);

    zen_tcp_close(lslot);
    printf("          TCP passive LISTEN/ACCEPT, /api/status, /api/led, /api/ota & /ws 101 verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 23: ZenTLS Phase 9a Crypto Vectors (SHA-256, HMAC, HKDF, X25519, AEAD)
// -------------------------------------------------------------------------
static void test_zen_tls_crypto_vectors(void) {
    printf("[TEST 23] Verifying TLS 1.3 SHA-256, HMAC, HKDF, X25519 & ChaCha20-Poly1305...\n");

    // 1. FIPS 180-4 SHA-256("abc")
    uint8_t h[32];
    static const uint8_t exp_sha256_abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    zen_sha256((const uint8_t *)"abc", 3, h);
    assert(memcmp(h, exp_sha256_abc, 32) == 0);

    // 2. RFC 4231 Test Case 2: HMAC-SHA256("Jefe", "what do ya want for nothing?")
    static const uint8_t exp_hmac[32] = {
        0x5b,0xdc,0xc1,0x46,0xbf,0x60,0x75,0x4e,0x6a,0x04,0x24,0x26,0x08,0x95,0x75,0xc7,
        0x5a,0x00,0x3f,0x08,0x9d,0x27,0x39,0x83,0x9d,0xec,0x58,0xb9,0x64,0xec,0x38,0x43
    };
    zen_hmac_sha256((const uint8_t *)"Jefe", 4,
                    (const uint8_t *)"what do ya want for nothing?", 28, h);
    assert(memcmp(h, exp_hmac, 32) == 0);

    // 3. RFC 5869 Test Case 1: HKDF-SHA256 Extract & Expand
    uint8_t ikm[22], salt[13], info[10], prk[32], okm[42];
    memset(ikm, 0x0b, sizeof(ikm));
    for (size_t i = 0; i < 13; i++) salt[i] = (uint8_t)i;
    for (size_t i = 0; i < 10; i++) info[i] = (uint8_t)(0xf0 + i);
    static const uint8_t exp_okm[42] = {
        0x3c,0xb2,0x5f,0x25,0xfa,0xac,0xd5,0x7a,0x90,0x43,0x4f,0x64,0xd0,0x36,0x2f,0x2a,
        0x2d,0x2d,0x0a,0x90,0xcf,0x1a,0x5a,0x4c,0x5d,0xb0,0x2d,0x56,0xec,0xc4,0xc5,0xbf,
        0x34,0x00,0x72,0x08,0xd5,0xb8,0x87,0x18,0x58,0x65
    };
    zen_hkdf_extract(salt, sizeof(salt), ikm, sizeof(ikm), prk);
    zen_hkdf_expand(prk, info, sizeof(info), okm, sizeof(okm));
    assert(memcmp(okm, exp_okm, 42) == 0);

    // 4. RFC 7748 §6.1 X25519 Alice/Bob ECDHE vector
    static const uint8_t alice_priv[32] = {
        0x77,0x07,0x6d,0x0a,0x73,0x18,0xa5,0x7d,0x3c,0x16,0xc1,0x72,0x51,0xb2,0x66,0x45,
        0xdf,0x4c,0x2f,0x87,0xeb,0xc0,0x99,0x2a,0xb1,0x77,0xfb,0xa5,0x1d,0xb9,0x2c,0x2a
    };
    static const uint8_t bob_priv[32] = {
        0x5d,0xab,0x08,0x7e,0x62,0x4a,0x8a,0x4b,0x79,0xe1,0x7f,0x8b,0x83,0x80,0x0e,0xe6,
        0x6f,0x3b,0xb1,0x29,0x26,0x18,0xb6,0xfd,0x1c,0x2f,0x8b,0x27,0xff,0x88,0xe0,0xeb
    };
    static const uint8_t exp_alice_pub[32] = {
        0x85,0x20,0xf0,0x09,0x89,0x30,0xa7,0x54,0x74,0x8b,0x7d,0xdc,0xb4,0x3e,0xf7,0x5a,
        0x0d,0xbf,0x3a,0x0d,0x26,0x38,0x1a,0xf4,0xeb,0xa4,0xa9,0x8e,0xaa,0x9b,0x4e,0x6a
    };
    static const uint8_t exp_shared[32] = {
        0x4a,0x5d,0x9d,0x5b,0xa4,0xce,0x2d,0xe1,0x72,0x8e,0x3b,0xf4,0x80,0x35,0x0f,0x25,
        0xe0,0x7e,0x21,0xc9,0x47,0xd1,0x9e,0x33,0x76,0xf0,0x9b,0x3c,0x1e,0x16,0x17,0x42
    };
    uint8_t a_pub[32], b_pub[32], s1[32], s2[32];
    zen_x25519_base(a_pub, alice_priv);
    zen_x25519_base(b_pub, bob_priv);
    assert(memcmp(a_pub, exp_alice_pub, 32) == 0);
    zen_x25519(s1, alice_priv, b_pub);
    zen_x25519(s2, bob_priv, a_pub);
    assert(memcmp(s1, exp_shared, 32) == 0 && memcmp(s2, exp_shared, 32) == 0);

    // 5. RFC 8439 §2.8.2 ChaCha20-Poly1305 AEAD sunscreen test vector
    static const uint8_t cc_key[32] = {
        0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x8b,0x8c,0x8d,0x8e,0x8f,
        0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b,0x9c,0x9d,0x9e,0x9f
    };
    static const uint8_t cc_nonce[12] = {
        0x07,0x00,0x00,0x00,0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47
    };
    static const uint8_t cc_aad[12] = {
        0x50,0x51,0x52,0x53,0xc0,0xc1,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7
    };
    const char *pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    static const uint8_t exp_tag[16] = {
        0x1a,0xe1,0x0b,0x59,0x4f,0x09,0xe2,0x6a,0x7e,0x90,0x2e,0xcb,0xd0,0x60,0x06,0x91
    };
    uint8_t ct[128], dec[128], tag[16];
    size_t pt_len = strlen(pt);
    zen_chacha20_poly1305_seal(cc_key, cc_nonce, cc_aad, sizeof(cc_aad),
                               (const uint8_t *)pt, pt_len, ct, tag);
    assert(memcmp(tag, exp_tag, 16) == 0);
    assert(zen_chacha20_poly1305_open(cc_key, cc_nonce, cc_aad, sizeof(cc_aad),
                                      ct, pt_len, tag, dec));
    assert(memcmp(dec, pt, pt_len) == 0);
    tag[0] ^= 0x01;
    assert(!zen_chacha20_poly1305_open(cc_key, cc_nonce, cc_aad, sizeof(cc_aad),
                                       ct, pt_len, tag, dec));

    printf("          FIPS 180-4, RFC 4231, RFC 5869, RFC 7748 & RFC 8439 vectors verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 24: ZenTLS Phase 9b (Full RFC 8446 TLS 1.3 1-RTT Handshake & HTTPS)
// -------------------------------------------------------------------------
static uint32_t g_tls_srv_seq = 0x80000001U;
static int      g_tls_srv_stage = 0; // 0=expect CH, 1=expect CFin, 2=app data
static uint8_t  g_tls_srv_rx_key[32], g_tls_srv_rx_iv[12];
static uint8_t  g_tls_srv_tx_key[32], g_tls_srv_tx_iv[12];
static uint64_t g_tls_srv_rx_seq = 0, g_tls_srv_tx_seq = 0;
static uint8_t  g_tls_srv_c_app_key[32], g_tls_srv_c_app_iv[12];
static uint8_t  g_tls_srv_s_app_key[32], g_tls_srv_s_app_iv[12];

static void tls_test_nonce(const uint8_t iv[12], uint64_t seq, uint8_t out[12]) {
    memcpy(out, iv, 12);
    for (int i = 0; i < 8; i++) {
        out[11 - i] ^= (uint8_t)((seq >> (i * 8)) & 0xFFU);
    }
}

static size_t tls_test_build_enc_rec(uint8_t *out, const uint8_t key[32], const uint8_t iv[12],
                                     uint64_t *seq, uint8_t inner_type,
                                     const uint8_t *pt, size_t pt_len) {
    size_t inner_len = pt_len + 1;
    size_t rec_len   = inner_len + 16;
    out[0] = 23; out[1] = 0x03; out[2] = 0x03;
    out[3] = (uint8_t)(rec_len >> 8); out[4] = (uint8_t)(rec_len & 0xFFU);
    memcpy(out + 5, pt, pt_len);
    out[5 + pt_len] = inner_type;
    uint8_t nonce[12];
    tls_test_nonce(iv, (*seq)++, nonce);
    zen_chacha20_poly1305_seal(key, nonce, out, 5, out + 5, inner_len, out + 5, out + 5 + inner_len);
    return 5 + rec_len;
}

static int32_t mock_tls13_server_tx(const uint8_t *frame, uint16_t len) {
    mock_eth_tx(frame, len);
    if (len < 14 + 20 + 20 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) {
        return 0;
    }
    const uint8_t *tcp = frame + 34;
    uint16_t cli_port = (uint16_t)((tcp[0] << 8) | tcp[1]);
    uint16_t srv_port = (uint16_t)((tcp[2] << 8) | tcp[3]);
    uint32_t cli_seq  = ((uint32_t)tcp[4] << 24) | ((uint32_t)tcp[5] << 16) |
                        ((uint32_t)tcp[6] << 8)  | tcp[7];
    uint8_t  flags    = tcp[13];
    size_t   hdr_len  = (size_t)((tcp[12] >> 4) & 0x0FU) * 4U;
    size_t   ip_len   = (size_t)((frame[16] << 8) | frame[17]);
    size_t   dlen     = (ip_len > 20U + hdr_len) ? (ip_len - 20U - hdr_len) : 0U;

    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    if ((flags & 0x02U) && !(flags & 0x10U)) {
        g_tls_srv_seq = 0x80000001U;
        g_tls_srv_stage = 0;
        g_tls_srv_rx_seq = 0;
        g_tls_srv_tx_seq = 0;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, 0x80000000U, cli_seq + 1U, 0x12U, NULL, 0);
        return 0;
    }
    if (dlen == 0) {
        return 0;
    }

    const uint8_t *data = tcp + hdr_len;
    if (g_tls_srv_stage == 0 && data[0] == 22 && data[5] == 1) {
        // Parse client X25519 pubkey from end of ClientHello (last 32 bytes)
        size_t ch_len = (size_t)((data[3] << 8) | data[4]);
        const uint8_t *cli_pub = data + 5 + ch_len - 32;

        static const uint8_t srv_priv[32] = {
            0x5d,0xab,0x08,0x7e,0x62,0x4a,0x8a,0x4b,0x79,0xe1,0x7f,0x8b,0x83,0x80,0x0e,0xe6,
            0x6f,0x3b,0xb1,0x29,0x26,0x18,0xb6,0xfd,0x1c,0x2f,0x8b,0x27,0xff,0x88,0xe0,0xeb
        };
        uint8_t srv_pub[32], shared[32];
        zen_x25519_base(srv_pub, srv_priv);
        zen_x25519(shared, srv_priv, cli_pub);

        // Build ServerHello (86B hs body + 4B hs hdr = 90B)
        uint8_t sh[128];
        memset(sh, 0, sizeof(sh));
        size_t p = 0;
        sh[p++] = 22; sh[p++] = 0x03; sh[p++] = 0x03; sh[p++] = 0; sh[p++] = 90;
        sh[p++] = 2;  sh[p++] = 0; sh[p++] = 0; sh[p++] = 86;
        sh[p++] = 0x03; sh[p++] = 0x03;
        p += 32; // server random
        sh[p++] = 0; // empty session id
        sh[p++] = 0x13; sh[p++] = 0x03; // TLS_CHACHA20_POLY1305_SHA256
        sh[p++] = 0x00;
        sh[p++] = 0x00; sh[p++] = 46; // extensions len
        // supported_versions (0x002B) = 0x0304
        sh[p++] = 0x00; sh[p++] = 0x2B; sh[p++] = 0x00; sh[p++] = 0x02; sh[p++] = 0x03; sh[p++] = 0x04;
        // key_share (0x0033) = x25519 + 32B pub
        sh[p++] = 0x00; sh[p++] = 0x33; sh[p++] = 0x00; sh[p++] = 36;
        sh[p++] = 0x00; sh[p++] = 0x1D; sh[p++] = 0x00; sh[p++] = 32;
        memcpy(sh + p, srv_pub, 32); p += 32;

        // Compute TLS 1.3 key schedule
        zen_sha256_ctx_t th;
        zen_sha256_init(&th);
        zen_sha256_update(&th, data + 5, ch_len);
        zen_sha256_update(&th, sh + 5, 90);
        zen_sha256_ctx_t snap = th;
        uint8_t th_sh[32], empty_h[32], zeros[32] = {0};
        zen_sha256_final(&snap, th_sh);
        zen_sha256(NULL, 0, empty_h);

        uint8_t early[32], d_early[32], hs_sec[32], c_hs[32], s_hs[32];
        zen_hkdf_extract(NULL, 0, zeros, 32, early);
        zen_tls13_hkdf_expand_label(early, "derived", empty_h, 32, d_early, 32);
        zen_hkdf_extract(d_early, 32, shared, 32, hs_sec);
        zen_tls13_hkdf_expand_label(hs_sec, "c hs traffic", th_sh, 32, c_hs, 32);
        zen_tls13_hkdf_expand_label(hs_sec, "s hs traffic", th_sh, 32, s_hs, 32);
        zen_tls13_hkdf_expand_label(c_hs, "key", NULL, 0, g_tls_srv_rx_key, 32);
        zen_tls13_hkdf_expand_label(c_hs, "iv",  NULL, 0, g_tls_srv_rx_iv,  12);
        zen_tls13_hkdf_expand_label(s_hs, "key", NULL, 0, g_tls_srv_tx_key, 32);
        zen_tls13_hkdf_expand_label(s_hs, "iv",  NULL, 0, g_tls_srv_tx_iv,  12);

        // EncryptedExtensions (empty: 08 00 00 02 00 00) + Server Finished (14 00 00 20 + HMAC)
        uint8_t hs_flight[42];
        hs_flight[0] = 8; hs_flight[1] = 0; hs_flight[2] = 0; hs_flight[3] = 2;
        hs_flight[4] = 0; hs_flight[5] = 0;
        zen_sha256_update(&th, hs_flight, 6);
        snap = th;
        uint8_t th_ee[32], s_fin_key[32];
        zen_sha256_final(&snap, th_ee);
        zen_tls13_hkdf_expand_label(s_hs, "finished", NULL, 0, s_fin_key, 32);
        hs_flight[6] = 20; hs_flight[7] = 0; hs_flight[8] = 0; hs_flight[9] = 32;
        zen_hmac_sha256(s_fin_key, 32, th_ee, 32, hs_flight + 10);
        zen_sha256_update(&th, hs_flight + 6, 36);

        // Precompute application traffic keys
        snap = th;
        uint8_t th_sfin[32], d_hs[32], master[32], c_app[32], s_app[32];
        zen_sha256_final(&snap, th_sfin);
        zen_tls13_hkdf_expand_label(hs_sec, "derived", empty_h, 32, d_hs, 32);
        zen_hkdf_extract(d_hs, 32, zeros, 32, master);
        zen_tls13_hkdf_expand_label(master, "c ap traffic", th_sfin, 32, c_app, 32);
        zen_tls13_hkdf_expand_label(master, "s ap traffic", th_sfin, 32, s_app, 32);
        zen_tls13_hkdf_expand_label(c_app, "key", NULL, 0, g_tls_srv_c_app_key, 32);
        zen_tls13_hkdf_expand_label(c_app, "iv",  NULL, 0, g_tls_srv_c_app_iv,  12);
        zen_tls13_hkdf_expand_label(s_app, "key", NULL, 0, g_tls_srv_s_app_key, 32);
        zen_tls13_hkdf_expand_label(s_app, "iv",  NULL, 0, g_tls_srv_s_app_iv,  12);

        // Send ServerHello + encrypted flight in one TCP segment
        uint8_t wire[256];
        memcpy(wire, sh, p);
        size_t enc_len = tls_test_build_enc_rec(wire + p, g_tls_srv_tx_key, g_tls_srv_tx_iv,
                                                &g_tls_srv_tx_seq, 22, hs_flight, 42);
        g_tls_srv_stage = 1;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_tls_srv_seq, cli_seq + (uint32_t)dlen,
                        0x18U, wire, (uint16_t)(p + enc_len));
        g_tls_srv_seq += (uint32_t)(p + enc_len);
    } else if (g_tls_srv_stage == 1) {
        // ACK CCS or encrypted Client Finished
        if (data[0] == 23) {
            g_tls_srv_stage = 2;
            memcpy(g_tls_srv_rx_key, g_tls_srv_c_app_key, 32);
            memcpy(g_tls_srv_rx_iv,  g_tls_srv_c_app_iv,  12);
            memcpy(g_tls_srv_tx_key, g_tls_srv_s_app_key, 32);
            memcpy(g_tls_srv_tx_iv,  g_tls_srv_s_app_iv,  12);
            g_tls_srv_rx_seq = 0;
            g_tls_srv_tx_seq = 0;
        }
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_tls_srv_seq, cli_seq + (uint32_t)dlen,
                        0x10U, NULL, 0);
    } else if (g_tls_srv_stage == 2 && data[0] == 23) {
        // Decrypt client HTTPS GET request, then reply with encrypted HTTP 200 + close_notify!
        size_t rlen = (size_t)((data[3] << 8) | data[4]);
        uint8_t pt[256], nonce[12];
        tls_test_nonce(g_tls_srv_rx_iv, g_tls_srv_rx_seq++, nonce);
        assert(zen_chacha20_poly1305_open(g_tls_srv_rx_key, nonce, data, 5,
                                          data + 5, rlen - 16, data + 5 + rlen - 16, pt));
        assert(memcmp(pt, "GET / HTTP/1.1", 14) == 0);

        const char *http_resp = "HTTP/1.1 200 OK\r\n\r\nZenTLS-1.3";
        uint8_t wire[192];
        size_t n1 = tls_test_build_enc_rec(wire, g_tls_srv_tx_key, g_tls_srv_tx_iv,
                                           &g_tls_srv_tx_seq, 23,
                                           (const uint8_t *)http_resp, strlen(http_resp));
        uint8_t cn[2] = { 1, 0 };
        size_t n2 = tls_test_build_enc_rec(wire + n1, g_tls_srv_tx_key, g_tls_srv_tx_iv,
                                           &g_tls_srv_tx_seq, 21, cn, 2);
        g_tls_srv_stage = 3;
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_tls_srv_seq, cli_seq + (uint32_t)dlen,
                        0x18U, wire, (uint16_t)(n1 + n2));
        g_tls_srv_seq += (uint32_t)(n1 + n2);
    } else {
        inject_mock_tcp(gw_mac, sta_mac, 0xC0A80101U, 0xC0A8018EU,
                        srv_port, cli_port, g_tls_srv_seq, cli_seq + (uint32_t)dlen,
                        0x10U, NULL, 0);
    }
    return 0;
}

static void test_zen_tls13_handshake_and_https(void) {
    printf("[TEST 24] Verifying RFC 8446 TLS 1.3 1-RTT handshake & HTTPS GET...\n");
    static const uint8_t sta_mac[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA4 };
    static const uint8_t gw_mac[6]  = { 0x10, 0x6F, 0x3F, 0x64, 0xDC, 0xC2 };

    zen_net_init(sta_mac, (void *)mock_tls13_server_tx);
    zen_net_set_static(0xC0A8018EU, 0xFFFFFF00U, 0xC0A80101U, 0xC0A80101U);
    zen_net_set_link(true);

    uint8_t arp_rep[42];
    memset(arp_rep, 0, sizeof(arp_rep));
    memcpy(arp_rep + 0, sta_mac, 6);
    memcpy(arp_rep + 6, gw_mac, 6);
    arp_rep[12] = 0x08; arp_rep[13] = 0x06;
    arp_rep[15] = 1; arp_rep[16] = 0x08; arp_rep[18] = 6; arp_rep[19] = 4; arp_rep[21] = 2;
    memcpy(arp_rep + 22, gw_mac, 6);
    arp_rep[28] = 192; arp_rep[29] = 168; arp_rep[30] = 1; arp_rep[31] = 1;
    zen_net_rx_frame(arp_rep, sizeof(arp_rep));

    uint8_t out[128];
    int32_t n = zen_https_get("192.168.1.1", 443, "/", out, sizeof(out), 200);
    assert(n == (int32_t)strlen("HTTP/1.1 200 OK\r\n\r\nZenTLS-1.3"));
    assert(strcmp((char *)out, "HTTP/1.1 200 OK\r\n\r\nZenTLS-1.3") == 0);
    assert(!zen_tls_is_connected());

    printf("          TLS 1.3 X25519 + ChaCha20-Poly1305 handshake & HTTPS GET verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 25: ZenBLE Pure Zen-C HCI + GAP Scanner & Advertiser
// -------------------------------------------------------------------------
static void (*g_mock_ble_evt_cb)(const uint8_t *ev, uint16_t len) = NULL;
static void (*g_mock_ble_acl_cb)(const uint8_t *acl, uint16_t len) = NULL;
static uint16_t g_mock_ble_opcodes[16];
static uint32_t g_mock_ble_cmd_count = 0;
static uint8_t  g_mock_ble_last_adv_data[32];
static uint8_t  g_mock_ble_last_adv_len = 0;
static uint8_t  g_mock_ble_last_acl_tx[260];
static uint16_t g_mock_ble_last_acl_tx_len = 0;
static uint32_t g_mock_ble_acl_tx_count = 0;
static bool     g_mock_ble_central_mode = false;
static uint16_t g_mock_ble_async_op = 0;
static uint8_t  g_mock_ble_async_params[32];
static uint8_t  g_mock_ble_async_plen = 0;

int32_t ble_drv_init(void) { return 0; }
int32_t ble_drv_read_bd_addr(uint8_t out_mac[6]) {
    static const uint8_t local[6] = { 0x40, 0x4C, 0xCA, 0x53, 0xA2, 0xA6 };
    memcpy(out_mac, local, 6);
    return 0;
}
int32_t ble_drv_hci_cmd_async(uint16_t opcode, const uint8_t *params, uint8_t plen) {
    g_mock_ble_async_op = opcode;
    g_mock_ble_async_plen = (plen <= sizeof(g_mock_ble_async_params)) ? plen : (uint8_t)sizeof(g_mock_ble_async_params);
    if (params && g_mock_ble_async_plen > 0) {
        memcpy(g_mock_ble_async_params, params, g_mock_ble_async_plen);
    }
    return 0;
}
void ble_drv_set_evt_cb(void *cb) {
    g_mock_ble_evt_cb = (void (*)(const uint8_t *, uint16_t))cb;
}
void ble_drv_set_acl_cb(void *cb) {
    g_mock_ble_acl_cb = (void (*)(const uint8_t *, uint16_t))cb;
}
int32_t ble_drv_acl_tx(const uint8_t *acl, uint16_t len) {
    if (len > sizeof(g_mock_ble_last_acl_tx)) len = (uint16_t)sizeof(g_mock_ble_last_acl_tx);
    memcpy(g_mock_ble_last_acl_tx, acl, len);
    g_mock_ble_last_acl_tx_len = len;
    g_mock_ble_acl_tx_count++;

    if (g_mock_ble_central_mode && g_mock_ble_acl_cb && len >= 9) {
        uint8_t op = acl[8];
        uint8_t rsp[64];
        uint16_t rlen = 0;
        if (op == 0x02) { // Exchange MTU Req -> MTU Rsp (185)
            rsp[0] = 0x03; rsp[1] = 185; rsp[2] = 0;
            rlen = 3;
        } else if (op == 0x10) { // Read By Group Type Req
            uint16_t sh = (uint16_t)acl[9] | ((uint16_t)acl[10] << 8);
            if (sh == 1) {
                rsp[0] = 0x11; rsp[1] = 6;
                rsp[2] = 0x01; rsp[3] = 0x00; rsp[4] = 0x05; rsp[5] = 0x00; rsp[6] = 0x0F; rsp[7] = 0x18; // Battery 0x180F
                rlen = 8;
            } else {
                rsp[0] = 0x01; rsp[1] = 0x10; rsp[2] = (uint8_t)sh; rsp[3] = (uint8_t)(sh >> 8); rsp[4] = 0x0A;
                rlen = 5;
            }
        } else if (op == 0x0A) { // Read Req -> "95%"
            rsp[0] = 0x0B; rsp[1] = '9'; rsp[2] = '5'; rsp[3] = '%';
            rlen = 4;
        } else if (op == 0x12) { // Write Req -> Write Rsp
            rsp[0] = 0x13;
            rlen = 1;
        }
        if (rlen > 0) {
            uint8_t pkt[80];
            uint16_t l2 = (uint16_t)(rlen + 4);
            pkt[0] = acl[0]; pkt[1] = acl[1];
            pkt[2] = (uint8_t)(l2 & 0xFF); pkt[3] = (uint8_t)(l2 >> 8);
            pkt[4] = (uint8_t)(rlen & 0xFF); pkt[5] = (uint8_t)(rlen >> 8);
            pkt[6] = 0x04; pkt[7] = 0x00;
            memcpy(pkt + 8, rsp, rlen);
            g_mock_ble_acl_cb(pkt, (uint16_t)(8 + rlen));
        }
    }
    return 0;
}
int32_t ble_drv_hci_cmd_sync(uint16_t opcode, const uint8_t *params, uint8_t plen,
                             uint8_t *rsp_out, uint8_t rsp_cap, uint32_t timeout_ms) {
    (void)timeout_ms;
    if (g_mock_ble_cmd_count < 16) {
        g_mock_ble_opcodes[g_mock_ble_cmd_count] = opcode;
    }
    g_mock_ble_cmd_count++;
    if (opcode == 0x2008 && params != NULL && plen >= 1) {
        g_mock_ble_last_adv_len = params[0];
        if (g_mock_ble_last_adv_len <= 31 && plen >= 1 + g_mock_ble_last_adv_len) {
            memcpy(g_mock_ble_last_adv_data, params + 1, g_mock_ble_last_adv_len);
        }
    }
    if (rsp_out && rsp_cap >= 6) {
        if (opcode == 0x200D || opcode == 0x0406) {
            rsp_out[0] = 0x0F; // Command Status
            rsp_out[1] = 4;
            rsp_out[2] = 0x00; // Status: Success
            rsp_out[3] = 1;
            rsp_out[4] = (uint8_t)(opcode & 0xFF);
            rsp_out[5] = (uint8_t)((opcode >> 8) & 0xFF);
        } else {
            rsp_out[0] = 0x0E; // Command Complete
            rsp_out[1] = 4;
            rsp_out[2] = 1;
            rsp_out[3] = (uint8_t)(opcode & 0xFF);
            rsp_out[4] = (uint8_t)((opcode >> 8) & 0xFF);
            rsp_out[5] = 0x00; // Status: Success
        }
    }
    if (opcode == 0x200D && g_mock_ble_central_mode && g_mock_ble_evt_cb) {
        // Immediately deliver LE Connection Complete (Central role=0, handle=0x0041)
        uint8_t cev[] = {
            0x3E, 19, 0x01, 0x00, 0x41, 0x00, 0x00, 0x00,
            0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
            0x18, 0x00, 0x00, 0x00, 0x90, 0x01, 0x00
        };
        g_mock_ble_evt_cb(cev, sizeof(cev));
    }
    return 6;
}

static void test_zen_ble_hci_gap_scan_and_adv(void) {
    printf("[TEST 25] Verifying ZenBLE HCI setup, GAP scanner dedup/name merge, and advertiser...\n");
    g_mock_ble_cmd_count = 0;
    g_mock_ble_evt_cb = NULL;
    g_mock_ble_last_adv_len = 0;

    // 1. Host init: should register event callback + Set Event Mask (0x0C01) + LE Set Event Mask (0x2001)
    assert(zen_ble_init() == 0);
    assert(g_mock_ble_evt_cb != NULL);
    assert(g_mock_ble_cmd_count == 2);
    assert(g_mock_ble_opcodes[0] == 0x0C01);
    assert(g_mock_ble_opcodes[1] == 0x2001);

    // 2. AD Complete Local Name parser
    uint8_t ad_sample[] = { 0x02, 0x01, 0x06, 0x0B, 0x09,
                            'Z','e','n','R','T','O','S','-','C','6' };
    char parsed_name[32];
    assert(zen_ble_parse_ad_name(ad_sample, sizeof(ad_sample), parsed_name, sizeof(parsed_name)));
    assert(strcmp(parsed_name, "ZenRTOS-C6") == 0);

    // 3. Active GAP scan + LE Advertising Report (unnamed) + SCAN_RSP (named) dedup merge
    g_mock_ble_cmd_count = 0;
    assert(zen_ble_scan_start() == 0);
    assert(g_mock_ble_cmd_count == 2);
    assert(g_mock_ble_opcodes[0] == 0x200B); // LE Set Scan Parameters
    assert(g_mock_ble_opcodes[1] == 0x200C); // LE Set Scan Enable (1)

    // Inject ADV_IND (no name) from 11:22:33:44:55:66 (wire LSB-first: 66 55 44 33 22 11)
    uint8_t adv_rpt1[] = {
        0x3E, 15,   // LE Meta Event, plen=15
        0x02,       // Subevent: LE Advertising Report
        0x01,       // Num_Reports = 1
        0x00,       // Event_Type = ADV_IND
        0x01,       // Address_Type = Random
        0x66, 0x55, 0x44, 0x33, 0x22, 0x11, // BD_ADDR (LSB first)
        0x03,       // Data_Length = 3
        0x02, 0x01, 0x06, // Flags only
        (uint8_t)(-62)    // RSSI = -62 dBm
    };
    g_mock_ble_evt_cb(adv_rpt1, sizeof(adv_rpt1));
    assert(zen_ble_scan_count() == 1);

    // Inject SCAN_RSP from same MAC with Complete Local Name "ZenSensor" and stronger RSSI -54 dBm
    uint8_t adv_rpt2[] = {
        0x3E, 23,   // LE Meta Event, plen=23
        0x02,       // Subevent: LE Advertising Report
        0x01,       // Num_Reports = 1
        0x04,       // Event_Type = SCAN_RSP
        0x01,       // Address_Type = Random
        0x66, 0x55, 0x44, 0x33, 0x22, 0x11,
        11,         // Data_Length = 11
        10, 0x09, 'Z','e','n','S','e','n','s','o','r',
        (uint8_t)(-54)
    };
    g_mock_ble_evt_cb(adv_rpt2, sizeof(adv_rpt2));
    assert(zen_ble_scan_count() == 1); // Deduplicated into same slot

    uint8_t mac[6];
    uint8_t atype = 0;
    int8_t  rssi = 0;
    char    name[32];
    assert(zen_ble_scan_get_entry(0, mac, &atype, &rssi, name, sizeof(name)));
    assert(mac[0] == 0x11 && mac[1] == 0x22 && mac[5] == 0x66);
    assert(atype == 1);
    assert(rssi == -54);
    assert(strcmp(name, "ZenSensor") == 0);
    assert(zen_ble_scan_stop() == 0);

    // 4. Connectable Peripheral Advertiser (ADV_IND)
    g_mock_ble_cmd_count = 0;
    assert(zen_ble_adv_start("ZenRTOS-C6") == 0);
    assert(zen_ble_is_advertising());
    assert(strcmp(zen_ble_get_adv_name(), "ZenRTOS-C6") == 0);
    assert(g_mock_ble_cmd_count == 5);
    assert(g_mock_ble_opcodes[0] == 0x200A); // LE Set Adv Enable (0, clean stop)
    assert(g_mock_ble_opcodes[1] == 0x2006); // LE Set Adv Params
    assert(g_mock_ble_opcodes[2] == 0x2008); // LE Set Adv Data
    assert(g_mock_ble_opcodes[3] == 0x2009); // LE Set Scan Rsp Data
    assert(g_mock_ble_opcodes[4] == 0x200A); // LE Set Adv Enable (1)
    assert(zen_ble_parse_ad_name(g_mock_ble_last_adv_data, g_mock_ble_last_adv_len, name, sizeof(name)));
    assert(strcmp(name, "ZenRTOS-C6") == 0);

    // 5. LE Connection Complete -> Disconnection Complete (auto re-advertise)
    uint8_t conn_ev[] = {
        0x3E, 19,
        0x01,       // Subevent: LE Connection Complete
        0x00,       // Status: Success
        0x40, 0x00, // Connection Handle = 0x0040
        0x01,       // Role = Peripheral
        0x00,       // Peer_Address_Type = Public
        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, // Peer BD_ADDR (LSB first -> FF:EE:DD:CC:BB:AA)
        0x18, 0x00, 0x00, 0x00, 0x2A, 0x00, 0x00
    };
    g_mock_ble_evt_cb(conn_ev, sizeof(conn_ev));
    assert(zen_ble_is_connected());
    assert(!zen_ble_is_advertising());
    assert(zen_ble_get_conn_handle() == 0x0040);
    zen_ble_get_peer_addr(mac);
    assert(mac[0] == 0xFF && mac[5] == 0xAA);

    uint8_t disc_ev[] = {
        0x05, 4,    // Disconnection Complete
        0x00,       // Status
        0x40, 0x00, // Handle = 0x0040
        0x13        // Reason: Remote User Terminated
    };
    g_mock_ble_evt_cb(disc_ev, sizeof(disc_ev));
    assert(!zen_ble_is_connected());
    assert(zen_ble_adv_stop() == 0);
    assert(!zen_ble_is_advertising());

    printf("          ZenBLE HCI + GAP scanner & connectable peripheral verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 26: ZenBLE L2CAP + ATT + GATT Server & Nordic UART Service (NUS)
// -------------------------------------------------------------------------
static char     g_mock_nus_rx_buf[64];
static uint16_t g_mock_nus_rx_len = 0;

static void mock_nus_rx_cb(const uint8_t *data, uint16_t len) {
    if (len >= sizeof(g_mock_nus_rx_buf)) len = (uint16_t)(sizeof(g_mock_nus_rx_buf) - 1);
    memcpy(g_mock_nus_rx_buf, data, len);
    g_mock_nus_rx_buf[len] = '\0';
    g_mock_nus_rx_len = len;
}

static void inject_mock_att(uint16_t conn_h, const uint8_t *pdu, uint16_t pdu_len) {
    uint8_t acl[260];
    uint16_t l2cap_total = (uint16_t)(pdu_len + 4);
    acl[0] = (uint8_t)(conn_h & 0xFF);
    acl[1] = (uint8_t)((conn_h >> 8) & 0x0F);
    acl[2] = (uint8_t)(l2cap_total & 0xFF);
    acl[3] = (uint8_t)(l2cap_total >> 8);
    acl[4] = (uint8_t)(pdu_len & 0xFF);
    acl[5] = (uint8_t)(pdu_len >> 8);
    acl[6] = 0x04; acl[7] = 0x00; // CID = 0x0004 (ATT)
    memcpy(acl + 8, pdu, pdu_len);
    g_mock_ble_last_acl_tx_len = 0;
    g_mock_ble_acl_cb(acl, (uint16_t)(8 + pdu_len));
}

static void test_zen_ble_gatt_server_and_nus(void) {
    printf("[TEST 26] Verifying ZenBLE L2CAP/ATT/GATT Server, NUS RX/TX & CCCD...\n");
    assert(g_mock_ble_acl_cb != NULL);
    zen_ble_nus_set_rx_cb((void *)mock_nus_rx_cb);

    // Connect peer (handle 0x0040)
    uint8_t conn_ev[] = {
        0x3E, 19, 0x01, 0x00, 0x40, 0x00, 0x01, 0x00,
        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
        0x18, 0x00, 0x00, 0x00, 0x2A, 0x00, 0x00
    };
    g_mock_ble_evt_cb(conn_ev, sizeof(conn_ev));
    assert(zen_ble_is_connected());

    // 1. Exchange MTU Request (247) -> Exchange MTU Response (247)
    uint8_t mtu_req[] = { 0x02, 247, 0 };
    inject_mock_att(0x0040, mtu_req, sizeof(mtu_req));
    assert(g_mock_ble_last_acl_tx_len == 8 + 3);
    assert(g_mock_ble_last_acl_tx[8] == 0x03);
    assert(zen_ble_gatt_get_mtu() == 247);

    // 2. Primary Service Discovery (0x0001..0xFFFF -> GAP 0x1800 + DIS 0x180A)
    uint8_t grp_req1[] = { 0x10, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28 };
    inject_mock_att(0x0040, grp_req1, sizeof(grp_req1));
    assert(g_mock_ble_last_acl_tx[8] == 0x11);
    assert(g_mock_ble_last_acl_tx[9] == 6); // 6 bytes per 16-bit service
    assert(g_mock_ble_last_acl_tx_len == 8 + 2 + 12);

    // Primary Service Discovery pass 2 (0x000D..0xFFFF -> 128-bit NUS service)
    uint8_t grp_req2[] = { 0x10, 0x0D, 0x00, 0xFF, 0xFF, 0x00, 0x28 };
    inject_mock_att(0x0040, grp_req2, sizeof(grp_req2));
    assert(g_mock_ble_last_acl_tx[8] == 0x11);
    assert(g_mock_ble_last_acl_tx[9] == 20); // 20 bytes for 128-bit NUS UUID
    assert(g_mock_ble_last_acl_tx[8 + 2 + 16] == 0x01); // NUS byte12 = 0x01
    assert(g_mock_ble_last_acl_tx[8 + 2 + 19] == 0x6E); // NUS byte15 = 0x6E

    // 3. Characteristic Discovery on NUS (0x000D..0x0012 -> NUS RX + NUS TX)
    uint8_t char_req[] = { 0x08, 0x0D, 0x00, 0x12, 0x00, 0x03, 0x28 };
    inject_mock_att(0x0040, char_req, sizeof(char_req));
    assert(g_mock_ble_last_acl_tx[8] == 0x09);
    assert(g_mock_ble_last_acl_tx[9] == 21); // 2B handle + 1B props + 2B val_h + 16B UUID
    assert(g_mock_ble_last_acl_tx_len == 8 + 2 + 42);

    // 4. Find Information for CCCD (0x0012..0x0012 -> 0x2902)
    uint8_t fi_req[] = { 0x04, 0x12, 0x00, 0x12, 0x00 };
    inject_mock_att(0x0040, fi_req, sizeof(fi_req));
    assert(g_mock_ble_last_acl_tx[8] == 0x05);
    assert(g_mock_ble_last_acl_tx[9] == 1); // 16-bit UUIDs
    assert(g_mock_ble_last_acl_tx[12] == 0x02 && g_mock_ble_last_acl_tx[13] == 0x29);

    // 5. Read Device Name (handle 0x0003) & Manufacturer (handle 0x0008)
    uint8_t rd_name[] = { 0x0A, 0x03, 0x00 };
    inject_mock_att(0x0040, rd_name, sizeof(rd_name));
    assert(g_mock_ble_last_acl_tx[8] == 0x0B);
    assert(memcmp(&g_mock_ble_last_acl_tx[9], "ZenRTOS-C6", 10) == 0);

    uint8_t rd_mfg[] = { 0x0A, 0x08, 0x00 };
    inject_mock_att(0x0040, rd_mfg, sizeof(rd_mfg));
    assert(g_mock_ble_last_acl_tx[8] == 0x0B);
    assert(memcmp(&g_mock_ble_last_acl_tx[9], "ZenRTOS", 7) == 0);

    // 6. Enable NUS TX Notifications via CCCD Write Request (handle 0x0012 = 0x0001)
    assert(!zen_ble_nus_is_subscribed());
    uint8_t wr_cccd[] = { 0x12, 0x12, 0x00, 0x01, 0x00 };
    inject_mock_att(0x0040, wr_cccd, sizeof(wr_cccd));
    assert(g_mock_ble_last_acl_tx[8] == 0x13); // ATT Write Response
    assert(zen_ble_nus_is_subscribed());

    // 7. Write NUS RX via Write Command (handle 0x000F = "hello-ble")
    g_mock_nus_rx_len = 0;
    uint8_t wr_nus[] = { 0x52, 0x0F, 0x00, 'h','e','l','l','o','-','b','l','e' };
    inject_mock_att(0x0040, wr_nus, sizeof(wr_nus));
    assert(g_mock_nus_rx_len == 9);
    assert(strcmp(g_mock_nus_rx_buf, "hello-ble") == 0);
    assert(zen_ble_nus_rx_count() == 1);

    // 8. Send NUS TX Notification ("pong") -> ATT 0x1B on handle 0x0011
    g_mock_ble_last_acl_tx_len = 0;
    assert(zen_ble_nus_notify((const uint8_t *)"pong", 4) == 4);
    assert(g_mock_ble_last_acl_tx[8] == 0x1B);
    assert(g_mock_ble_last_acl_tx[9] == 0x11 && g_mock_ble_last_acl_tx[10] == 0x00);
    assert(memcmp(&g_mock_ble_last_acl_tx[11], "pong", 4) == 0);
    assert(zen_ble_nus_tx_count() == 1);

    // 9. Disconnect resets MTU to 23 and clears CCCD subscription
    uint8_t disc_ev[] = { 0x05, 4, 0x00, 0x40, 0x00, 0x13 };
    g_mock_ble_evt_cb(disc_ev, sizeof(disc_ev));
    assert(!zen_ble_is_connected());
    assert(zen_ble_gatt_get_mtu() == 23);
    assert(!zen_ble_nus_is_subscribed());

    printf("          ZenBLE L2CAP/ATT/GATT Server & NUS verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 27: ZenBLE GAP Central & ATT/GATT Client (Phase B4)
// -------------------------------------------------------------------------
static uint16_t g_mock_gattc_ntf_h = 0;
static char     g_mock_gattc_ntf_val[32];

static void mock_gattc_notify_cb(uint16_t handle, const uint8_t *data, uint16_t len) {
    g_mock_gattc_ntf_h = handle;
    if (len >= sizeof(g_mock_gattc_ntf_val)) len = (uint16_t)(sizeof(g_mock_gattc_ntf_val) - 1);
    memcpy(g_mock_gattc_ntf_val, data, len);
    g_mock_gattc_ntf_val[len] = '\0';
}

static void test_zen_ble_central_and_gatt_client(void) {
    printf("[TEST 27] Verifying ZenBLE GAP Central connect, GATT Client & Notify RX...\n");
    g_mock_ble_central_mode = true;
    g_mock_ble_cmd_count = 0;
    zen_ble_gattc_set_notify_cb((void *)mock_gattc_notify_cb);

    uint8_t sensor_mac[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    assert(zen_ble_connect(sensor_mac, 0, 100) == 0);
    assert(zen_ble_is_connected());
    assert(zen_ble_get_role() == 0); // Central
    assert(zen_ble_get_conn_handle() == 0x0041);

    // 1. Exchange MTU -> server caps at 185
    assert(zen_ble_gattc_exchange_mtu(247, 100) == 185);
    assert(zen_ble_gatt_get_mtu() == 185);

    // 2. Discover Primary Services -> Battery Service (0x180F, 0x0001..0x0005)
    uint16_t sh[4], eh[4], uu[4];
    int32_t scnt = zen_ble_gattc_discover_services(sh, eh, uu, 4, 100);
    assert(scnt == 1);
    assert(sh[0] == 1 && eh[0] == 5 && uu[0] == 0x180F);

    // 3. Read Characteristic -> "95%"
    uint8_t rbuf[16];
    int32_t rlen = zen_ble_gattc_read(0x0003, rbuf, sizeof(rbuf), 100);
    assert(rlen == 3 && memcmp(rbuf, "95%", 3) == 0);

    // 4. Write Characteristic -> ATT Write Response (0)
    assert(zen_ble_gattc_write(0x0004, (const uint8_t *)"\x01\x00", 2, 100) == 0);

    // 5. Async Handle Value Notification from remote sensor ("T=24.5C")
    uint8_t ntf_pdu[] = { 0x1B, 0x03, 0x00, 'T','=','2','4','.','5','C' };
    inject_mock_att(0x0041, ntf_pdu, sizeof(ntf_pdu));
    assert(g_mock_gattc_ntf_h == 0x0003);
    assert(strcmp(g_mock_gattc_ntf_val, "T=24.5C") == 0);
    assert(zen_ble_gattc_notify_rx_count() == 1);

    // 6. Disconnect -> HCI 0x0406
    g_mock_ble_cmd_count = 0;
    assert(zen_ble_disconnect() == 0);
    assert(g_mock_ble_cmd_count == 1 && g_mock_ble_opcodes[0] == 0x0406);
    g_mock_ble_central_mode = false;

    printf("          ZenBLE GAP Central & GATT Client verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 28: ZenKV Dual-Bank Wear-Leveled NVS & ZenFS Flash Filesystem
// -------------------------------------------------------------------------
#define MOCK_FLASH_BASE 0x180000UL
#define MOCK_FLASH_SIZE 0x280000UL // 2.5 MB (Slot B 0x180000..0x2FFFFF + ZenFS + ZenKV)
static uint8_t g_mock_flash[MOCK_FLASH_SIZE];
static uint8_t g_mock_slot_a[16384];
static uint32_t g_mock_ota_committed_size = 0;

int32_t bsp_ota_commit_and_reboot(uint32_t image_size) {
    if (image_size > sizeof(g_mock_slot_a)) return -1;
    memcpy(g_mock_slot_a, &g_mock_flash[ZEN_OTA_SLOT_B_ADDR - MOCK_FLASH_BASE], image_size);
    g_mock_ota_committed_size = image_size;
    return 0;
}

int32_t bsp_flash_erase_sector(uint32_t addr) {
    if (addr < MOCK_FLASH_BASE || (addr + 4096UL) > (MOCK_FLASH_BASE + MOCK_FLASH_SIZE)) return -1;
    if ((addr & 4095UL) != 0UL) return -1;
    memset(&g_mock_flash[addr - MOCK_FLASH_BASE], 0xFF, 4096UL);
    return 0;
}

int32_t bsp_flash_write(uint32_t addr, const uint8_t *src, uint32_t len) {
    if (!src || addr < MOCK_FLASH_BASE || (addr + len) > (MOCK_FLASH_BASE + MOCK_FLASH_SIZE)) return -1;
    // Enforce real NOR flash semantics: writing can only clear 1-bits to 0-bits
    uint32_t off = addr - MOCK_FLASH_BASE;
    for (uint32_t i = 0; i < len; i++) {
        g_mock_flash[off + i] &= src[i];
    }
    return 0;
}

int32_t bsp_flash_read(uint32_t addr, uint8_t *dst, uint32_t len) {
    if (!dst || addr < MOCK_FLASH_BASE || (addr + len) > (MOCK_FLASH_BASE + MOCK_FLASH_SIZE)) return -1;
    memcpy(dst, &g_mock_flash[addr - MOCK_FLASH_BASE], len);
    return 0;
}

static void test_zen_kv_and_zen_fs(void) {
    printf("[TEST 28] Verifying ZenKV dual-bank NVS compaction/CRC-32 & ZenFS...\n");
    memset(g_mock_flash, 0xFF, sizeof(g_mock_flash));

    // 1. Auto-format on blank NOR flash
    assert(zen_kv_init() == 0);
    assert(zen_kv_active_bank() == 0);
    assert(zen_kv_generation() == 1);
    assert(zen_kv_count() == 0);

    // 2. Set, overwrite, delete & remount persistence
    assert(zen_kv_set("wifi.ssid", (const uint8_t *)"Actiontec-2.4G", 14) == 0);
    assert(zen_kv_set("wifi.pass", (const uint8_t *)"secret123", 9) == 0);
    assert(zen_kv_set("temp.key",  (const uint8_t *)"ephemeral", 9) == 0);
    assert(zen_kv_set("wifi.pass", (const uint8_t *)"newpass456", 10) == 0);
    assert(zen_kv_del("temp.key") == 0);
    assert(zen_kv_count() == 2);

    // Simulate power-loss torn write at tail of Bank 0
    uint32_t tail = zen_kv_used_bytes();
    uint8_t torn[16] = { 0x4B, 0x5A, 0x01, 0x04, 0x04, 0x00, 0x00, 0x00, 'b','a','d','!', 'x','y','z','!' };
    bsp_flash_write(ZEN_FLASH_KV_BANK0 + tail, torn, sizeof(torn));

    // Remount from flash -> torn record rejected by CRC-32, valid keys intact!
    assert(zen_kv_init() == 0);
    assert(zen_kv_count() == 2);
    uint8_t vbuf[64];
    int32_t vn = zen_kv_get("wifi.pass", vbuf, sizeof(vbuf));
    assert(vn == 10 && memcmp(vbuf, "newpass456", 10) == 0);
    assert(zen_kv_get("temp.key", vbuf, sizeof(vbuf)) < 0);
    assert(zen_kv_get("bad!", vbuf, sizeof(vbuf)) < 0);

    // 3. Force automatic A/B bank compaction (fill Bank 0 > 64 KB)
    uint8_t payload[200];
    memset(payload, 'A', sizeof(payload));
    for (int i = 0; i < 320; i++) {
        payload[0] = (uint8_t)('0' + (i % 10));
        assert(zen_kv_set("churn", payload, sizeof(payload)) == 0);
    }
    assert(zen_kv_active_bank() == 1);
    assert(zen_kv_generation() == 2);
    assert(zen_kv_count() == 3);
    vn = zen_kv_get("wifi.ssid", vbuf, sizeof(vbuf));
    assert(vn == 14 && memcmp(vbuf, "Actiontec-2.4G", 14) == 0);

    // 4. ZenFS write, read, remount, CRC-32 corruption rejection, remove
    assert(zen_fs_init() == 0);
    assert(zen_fs_count() == 0);
    const char *doc = "ZenRTOS Flash File OK!";
    assert(zen_fs_write("config.txt", (const uint8_t *)doc, (uint32_t)strlen(doc)) == (int32_t)strlen(doc));
    assert(zen_fs_count() == 1);
    assert(zen_fs_init() == 0); // Remount from NOR flash
    assert(zen_fs_count() == 1);
    uint8_t fbuf[64];
    int32_t fn = zen_fs_read("config.txt", fbuf, sizeof(fbuf));
    assert(fn == (int32_t)strlen(doc) && memcmp(fbuf, doc, strlen(doc)) == 0);

    // Flip 1 bit in flash payload -> remount must reject corrupted file via CRC-32
    g_mock_flash[(ZEN_FLASH_FS_BASE - MOCK_FLASH_BASE) + 64] ^= 0x01;
    assert(zen_fs_init() == 0);
    assert(zen_fs_count() == 0);

    // Re-write and cleanly remove
    assert(zen_fs_write("log.txt", (const uint8_t *)"hello", 5) == 5);
    assert(zen_fs_remove("log.txt") == 0);
    assert(zen_fs_count() == 0);

    printf("          ZenKV wear-leveled compaction/CRC-32 & ZenFS verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 29: ZenSMP Crypto Vectors (c1, s1, RFC 4493 AES-CMAC) & Bonding
// -------------------------------------------------------------------------
static void inject_mock_smp(uint16_t conn_h, const uint8_t *pdu, uint16_t pdu_len) {
    uint8_t acl[64];
    uint16_t l2cap_total = (uint16_t)(pdu_len + 4);
    acl[0] = (uint8_t)(conn_h & 0xFF);
    acl[1] = (uint8_t)((conn_h >> 8) & 0x0F);
    acl[2] = (uint8_t)(l2cap_total & 0xFF);
    acl[3] = (uint8_t)(l2cap_total >> 8);
    acl[4] = (uint8_t)(pdu_len & 0xFF);
    acl[5] = (uint8_t)(pdu_len >> 8);
    acl[6] = 0x06; acl[7] = 0x00; // CID = 0x0006 (SMP)
    memcpy(acl + 8, pdu, pdu_len);
    g_mock_ble_last_acl_tx_len = 0;
    g_mock_ble_acl_cb(acl, (uint16_t)(8 + pdu_len));
}

static void test_zen_ble_smp_crypto_pairing_and_bonding(void) {
    printf("[TEST 29] Verifying ZenSMP c1/s1/AES-CMAC vectors, pairing & NVS bonds...\n");

    // 1. BT Core Spec Vol 3 Part H §D.2 c1 test vector
    uint8_t zero16[16] = {0};
    uint8_t r_vec[16]  = { 0x57,0x83,0xd5,0x21,0x56,0xad,0x6f,0x0e,0x63,0x88,0x27,0x4e,0xc6,0x70,0x2e,0xe0 };
    uint8_t ia_vec[6]  = { 0xa1,0xa2,0xa3,0xa4,0xa5,0xa6 };
    uint8_t ra_vec[6]  = { 0xb1,0xb2,0xb3,0xb4,0xb5,0xb6 };
    uint8_t preq_v[7]  = { 0x07,0x07,0x10,0x00,0x00,0x01,0x01 };
    uint8_t pres_v[7]  = { 0x05,0x00,0x08,0x00,0x00,0x03,0x02 };
    uint8_t c1_exp[16] = { 0x1e,0x1e,0x3f,0xef,0x87,0x89,0x88,0xea,0xd2,0xa7,0x4d,0xc5,0xbe,0xf1,0x3b,0x86 };
    uint8_t out[16];
    zen_ble_smp_c1(zero16, r_vec, preq_v, pres_v, 0x01, 0x00, ia_vec, ra_vec, out);
    assert(memcmp(out, c1_exp, 16) == 0);

    // 2. BT Core Spec Vol 3 Part H §D.3 s1 test vector
    uint8_t r1_vec[16] = { 0x00,0x0f,0x0e,0x0d,0x0c,0x0b,0x0a,0x09,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88 };
    uint8_t r2_vec[16] = { 0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff,0x00 };
    uint8_t s1_exp[16] = { 0x9a,0x1f,0xe1,0xf0,0xe8,0xb0,0xf4,0x9b,0x5b,0x42,0x16,0xae,0x79,0x6d,0xa0,0x62 };
    zen_ble_smp_s1(zero16, r1_vec, r2_vec, out);
    assert(memcmp(out, s1_exp, 16) == 0);

    // 3. RFC 4493 §4 AES-CMAC test vectors (0-byte and 16-byte)
    uint8_t cmac_key[16]  = { 0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c };
    uint8_t cmac_e0[16]   = { 0xbb,0x1d,0x69,0x29,0xe9,0x59,0x37,0x28,0x7f,0xa3,0x7d,0x12,0x9b,0x75,0x67,0x46 };
    uint8_t cmac_m16[16]  = { 0x6b,0xc1,0xbe,0xe2,0x2e,0x40,0x9f,0x96,0xe9,0x3d,0x7e,0x11,0x73,0x93,0x17,0x2a };
    uint8_t cmac_e16[16]  = { 0x07,0x0a,0x16,0xb4,0x6b,0x4d,0x41,0x44,0xf7,0x9b,0xdd,0x9d,0xd0,0x4a,0x28,0x7c };
    zen_ble_smp_aes_cmac(cmac_key, NULL, 0, out);
    assert(memcmp(out, cmac_e0, 16) == 0);
    zen_ble_smp_aes_cmac(cmac_key, cmac_m16, 16, out);
    assert(memcmp(out, cmac_e16, 16) == 0);

    // 4. Full SMP Pairing -> STK -> Encryption Change -> LTK Bond in ZenKV -> Reboot Reconnect!
    zen_ble_bond_clear_all();
    assert(zen_ble_bond_count() == 0);

    uint8_t conn_ev[] = {
        0x3E, 19, 0x01, 0x00, 0x40, 0x00, 0x01, 0x00,
        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
        0x18, 0x00, 0x00, 0x00, 0x2A, 0x00, 0x00
    };
    g_mock_ble_evt_cb(conn_ev, sizeof(conn_ev));

    // Enforce encryption policy -> unencrypted write must return ATT_ERR_INSUFFICIENT_ENC (0x0F)
    zen_ble_set_require_enc(true);
    uint8_t wr_unenc[] = { 0x12, 0x0F, 0x00, 'x' };
    inject_mock_att(0x0040, wr_unenc, sizeof(wr_unenc));
    assert(g_mock_ble_last_acl_tx[8] == 0x01 && g_mock_ble_last_acl_tx[12] == 0x0F);

    // Pairing Request (Just Works + Bonding=1) -> Pairing Response
    uint8_t preq_wire[7] = { 0x01, 0x03, 0x00, 0x01, 16, 0x00, 0x01 };
    inject_mock_smp(0x0040, preq_wire, 7);
    assert(g_mock_ble_last_acl_tx_len == 8 + 7 && g_mock_ble_last_acl_tx[8] == 0x02);
    uint8_t pres_wire[7];
    memcpy(pres_wire, &g_mock_ble_last_acl_tx[8], 7);

    // Compute Mconfirm using preq/pres/local_addr/peer_addr
    uint8_t preq_be[7], pres_be[7], mrand_be[16], mconf_be[16], mconf_wire[17];
    for (int i = 0; i < 7; i++) { preq_be[i] = preq_wire[6 - i]; pres_be[i] = pres_wire[6 - i]; }
    for (int i = 0; i < 16; i++) mrand_be[i] = (uint8_t)(0x10 + i);
    uint8_t peer_mac[6]  = { 0xFF,0xEE,0xDD,0xCC,0xBB,0xAA };
    uint8_t local_mac[6] = { 0x40,0x4C,0xCA,0x53,0xA2,0xA6 };
    zen_ble_smp_c1(zero16, mrand_be, preq_be, pres_be, 0, 0, peer_mac, local_mac, mconf_be);
    mconf_wire[0] = 0x03;
    for (int i = 0; i < 16; i++) mconf_wire[1 + i] = mconf_be[15 - i];
    inject_mock_smp(0x0040, mconf_wire, 17);
    assert(g_mock_ble_last_acl_tx[8] == 0x03); // Sconfirm

    // Send Mrand -> receive Srand
    uint8_t mrand_wire[17];
    mrand_wire[0] = 0x04;
    for (int i = 0; i < 16; i++) mrand_wire[1 + i] = mrand_be[15 - i];
    inject_mock_smp(0x0040, mrand_wire, 17);
    assert(g_mock_ble_last_acl_tx[8] == 0x04); // Srand

    // Controller requests LTK (EDIV=0, Rand=0) -> ZenSMP replies asynchronously with STK (0x201A)
    g_mock_ble_async_op = 0;
    uint8_t ltk_req_ev[15] = { 0x3E, 13, 0x05, 0x40, 0x00, 0,0,0,0,0,0,0,0, 0x00, 0x00 };
    g_mock_ble_evt_cb(ltk_req_ev, sizeof(ltk_req_ev));
    assert(g_mock_ble_async_op == 0x201A && g_mock_ble_async_plen == 18);

    // Controller fires HCI Encryption Change (0x08, status=0, enabled=1) -> Bond saved in ZenKV!
    uint8_t enc_ev[6] = { 0x08, 4, 0x00, 0x40, 0x00, 0x01 };
    g_mock_ble_evt_cb(enc_ev, sizeof(enc_ev));
    assert(zen_ble_is_encrypted());
    assert(zen_ble_bond_count() == 1);
    assert(g_mock_ble_last_acl_tx[8] == 0x07); // Last SMP PDU sent was Master Identification (EDIV + Rand)
    uint16_t saved_ediv = (uint16_t)g_mock_ble_last_acl_tx[9] | ((uint16_t)g_mock_ble_last_acl_tx[10] << 8);
    uint8_t  saved_rand[8];
    memcpy(saved_rand, &g_mock_ble_last_acl_tx[11], 8);

    // Simulate reboot: disconnect, reload ZenSMP bonds from ZenKV flash, reconnect & re-encrypt!
    uint8_t disc_ev[] = { 0x05, 4, 0x00, 0x40, 0x00, 0x13 };
    g_mock_ble_evt_cb(disc_ev, sizeof(disc_ev));
    assert(!zen_ble_is_encrypted());
    zen_ble_smp_init();
    assert(zen_ble_bond_count() == 1);

    g_mock_ble_async_op = 0;
    uint8_t reconn_ltk[15] = { 0x3E, 13, 0x05, 0x40, 0x00,
                               saved_rand[0],saved_rand[1],saved_rand[2],saved_rand[3],
                               saved_rand[4],saved_rand[5],saved_rand[6],saved_rand[7],
                               (uint8_t)(saved_ediv & 0xFF), (uint8_t)(saved_ediv >> 8) };
    g_mock_ble_evt_cb(reconn_ltk, sizeof(reconn_ltk));
    assert(g_mock_ble_async_op == 0x201A); // Replied with persisted LTK from ZenKV!
    zen_ble_set_require_enc(false);

    printf("          ZenSMP BT Core c1/s1, RFC 4493 AES-CMAC & NVS bonding verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 30: ZenOTA Streaming Slot B Staging, SHA-256 Verify & Atomic Commit
// -------------------------------------------------------------------------
static void test_zen_ota_streaming_verify_and_commit(void) {
    printf("[TEST 30] Verifying ZenOTA streaming staging, SHA-256 & atomic commit...\n");

    // 1. Reject invalid Direct-Boot header magic
    uint8_t bad_fw[128];
    memset(bad_fw, 0xAA, sizeof(bad_fw));
    assert(zen_ota_begin() == 0);
    assert(zen_ota_write(bad_fw, sizeof(bad_fw)) == 0);
    assert(zen_ota_finish(NULL) == -10);

    // 2. Build valid 10,000-byte Direct-Boot firmware image
    static uint8_t fw[10000];
    uint32_t magic = 0xAEDB041DUL;
    memcpy(fw + 0, &magic, 4);
    memcpy(fw + 4, &magic, 4);
    for (uint32_t i = 8; i < sizeof(fw); i++) {
        fw[i] = (uint8_t)((i * 37U + 11U) & 0xFFU);
    }
    uint8_t expected_sha[32];
    zen_sha256(fw, sizeof(fw), expected_sha);
    char exp_hex[65];
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        exp_hex[i * 2]     = hx[expected_sha[i] >> 4];
        exp_hex[i * 2 + 1] = hx[expected_sha[i] & 0xF];
    }
    exp_hex[64] = '\0';

    // 3. Reject wrong expected SHA-256
    char wrong_hex[65];
    memcpy(wrong_hex, exp_hex, 65);
    wrong_hex[0] = (wrong_hex[0] == '0') ? '1' : '0';
    assert(zen_ota_begin() == 0);
    assert(zen_ota_write(fw, sizeof(fw)) == 0);
    assert(zen_ota_finish(wrong_hex) == -12);

    // 4. Stream valid firmware in irregular chunks (513, 1024, 777 B) -> verify SHA-256
    assert(zen_ota_begin() == 0);
    uint32_t off = 0;
    const uint32_t steps[3] = { 513, 1024, 777 };
    int si = 0;
    while (off < sizeof(fw)) {
        uint32_t chunk = steps[si % 3];
        if (off + chunk > sizeof(fw)) chunk = (uint32_t)sizeof(fw) - off;
        assert(zen_ota_write(fw + off, chunk) == 0);
        off += chunk;
        si++;
    }
    assert(zen_ota_finish(exp_hex) == 0);

    uint32_t staged_sz = 0;
    uint8_t staged_sha[32];
    assert(zen_ota_verify_staged(&staged_sz, staged_sha));
    assert(staged_sz == sizeof(fw));
    assert(memcmp(staged_sha, expected_sha, 32) == 0);

    // 5. Flip 1 bit in Slot B NOR flash -> verify & apply MUST refuse!
    g_mock_flash[5000] ^= 0x04;
    assert(!zen_ota_verify_staged(&staged_sz, staged_sha));
    assert(zen_ota_apply() == -1);
    g_mock_flash[5000] ^= 0x04; // Restore bit

    // 6. Atomic commit Slot B -> Slot A
    g_mock_ota_committed_size = 0;
    memset(g_mock_slot_a, 0, sizeof(g_mock_slot_a));
    assert(zen_ota_apply() == 0);
    assert(g_mock_ota_committed_size == sizeof(fw));
    assert(memcmp(g_mock_slot_a, fw, sizeof(fw)) == 0);

    printf("          ZenOTA streaming Slot B, SHA-256 & atomic commit verified. [PASS]\n");
}

// -------------------------------------------------------------------------
// Test 31: Zen154 IEEE 802.15.4 MAC, ITU-T CRC-16 & RFC 6282 6LoWPAN
// -------------------------------------------------------------------------
static uint8_t  g_mock_zb_last_tx[128];
static uint8_t  g_mock_zb_last_tx_len = 0;

int32_t  zb_hal_init(void) { return 0; }
bool     zb_hal_is_inited(void) { return true; }
uint32_t zb_hal_get_version(void) { return 0x220105UL; }
int32_t  zb_hal_set_channel(uint8_t ch) { (void)ch; return 0; }
uint8_t  zb_hal_get_channel(void) { return 15; }
int32_t  zb_hal_set_pan_short(uint16_t pan, uint16_t sa) { (void)pan; (void)sa; return 0; }
int32_t  zb_hal_ed_scan(uint8_t ch, int8_t *out_rssi) { (void)ch; if (out_rssi) *out_rssi = -85; return 0; }
int32_t  zb_hal_rx_poll(uint8_t *o, uint8_t c, int8_t *r, uint32_t t) { (void)o; (void)c; (void)r; (void)t; return 0; }
int32_t  zb_hal_tx_frame(const uint8_t *mpdu, uint8_t len) {
    if (len > sizeof(g_mock_zb_last_tx)) len = (uint8_t)sizeof(g_mock_zb_last_tx);
    memcpy(g_mock_zb_last_tx, mpdu, len);
    g_mock_zb_last_tx_len = len;
    return 0;
}

static void test_zen_154_mac_and_6lowpan(void) {
    printf("[TEST 31] Verifying Zen154 802.15.4 MAC, CRC-16 FCS & RFC 6282 6LoWPAN...\n");

    // 1. ITU-T CRC-16 FCS (reflected 0x8408, init 0x0000) check
    const uint8_t crc_in[9] = { '1','2','3','4','5','6','7','8','9' };
    assert(zen_154_crc16(crc_in, 9) == 0x2189U); // Kermit / IEEE 802.15.4 FCS standard vector

    // 2. Build, transmit & parse IEEE 802.15.4 Data frame
    assert(zen_154_init(15, 0xCAFE, 0x1234) == 0);
    const char *msg = "Zen154-Sensor";
    assert(zen_154_tx_data(0x5678, (const uint8_t *)msg, strlen(msg)) == 0);
    assert(zen_154_get_tx_count() == 1);
    assert(g_mock_zb_last_tx_len == 9 + strlen(msg));

    uint8_t ft = 0, seq = 0;
    uint16_t pan = 0, dst = 0, src = 0;
    size_t poff = 0, plen = 0;
    assert(zen_154_parse_frame(g_mock_zb_last_tx, g_mock_zb_last_tx_len,
                               &ft, &seq, &pan, &dst, &src, &poff, &plen));
    assert(ft == 1 && pan == 0xCAFE && dst == 0x5678 && src == 0x1234);
    assert(plen == strlen(msg) && memcmp(g_mock_zb_last_tx + poff, msg, plen) == 0);

    // 3. RFC 6282 6LoWPAN IPHC + UDP NHC round-trip (48 B header -> 13 B compressed!)
    uint8_t ipv6_udp[64];
    memset(ipv6_udp, 0, sizeof(ipv6_udp));
    const char *udp_pay = "TEMP=23.4C";
    size_t pay_len = strlen(udp_pay);
    uint16_t udp_len = (uint16_t)(8 + pay_len);
    ipv6_udp[0] = 0x60;
    ipv6_udp[4] = (uint8_t)(udp_len >> 8); ipv6_udp[5] = (uint8_t)(udp_len & 0xFF);
    ipv6_udp[6] = 17; ipv6_udp[7] = 64;
    // Src fe80::ff:fe00:1234, Dst fe80::ff:fe00:5678
    ipv6_udp[8] = 0xFE; ipv6_udp[9] = 0x80; ipv6_udp[19] = 0xFF; ipv6_udp[20] = 0xFE;
    ipv6_udp[22] = 0x12; ipv6_udp[23] = 0x34;
    ipv6_udp[24] = 0xFE; ipv6_udp[25] = 0x80; ipv6_udp[35] = 0xFF; ipv6_udp[36] = 0xFE;
    ipv6_udp[38] = 0x56; ipv6_udp[39] = 0x78;
    // UDP Sport=5683 (CoAP), Dport=5683, Csum=0xABCD
    ipv6_udp[40] = 0x16; ipv6_udp[41] = 0x33;
    ipv6_udp[42] = 0x16; ipv6_udp[43] = 0x33;
    ipv6_udp[44] = (uint8_t)(udp_len >> 8); ipv6_udp[45] = (uint8_t)(udp_len & 0xFF);
    ipv6_udp[46] = 0xAB; ipv6_udp[47] = 0xCD;
    memcpy(ipv6_udp + 48, udp_pay, pay_len);

    uint8_t comp[64], decomp[64];
    int32_t clen = zen_6lowpan_compress_udp(ipv6_udp, 48 + pay_len, comp, sizeof(comp));
    assert(clen == (int32_t)(13 + pay_len)); // 35 bytes saved!
    int32_t dlen = zen_6lowpan_decompress_udp(comp, (size_t)clen, decomp, sizeof(decomp));
    assert(dlen == (int32_t)(48 + pay_len));
    assert(memcmp(decomp, ipv6_udp, 48 + pay_len) == 0);

    printf("          Zen154 802.15.4 MAC, CRC-16 & RFC 6282 6LoWPAN verified. [PASS]\n");
}

int main(void) {
    printf("====================================================\n");
    printf("      ZenRTOS Host Verification Test Suite         \n");
    printf("====================================================\n");

    test_stack_frame_integrity();
    test_priority_scheduling();
    test_sleep_and_systick_wakeup();
    test_mutex_priority_inheritance();
    test_semaphore_wait_signal();
    test_stack_watermark_and_overflow();
    test_runtime_stats_and_cpu_load();
    test_trace_buffer_and_fault_capture();
    test_message_queue_ipc();
    test_sem_and_mutex_timeouts();
    test_round_robin_and_task_delete();
    test_software_timers_and_isr_sem();
    test_wpa2_crypto_vectors();
    test_zen_net_arp_and_dhcp();
    test_zen_net_icmp_and_udp();
    test_zen_net_utils_dns_and_sntp();
    test_zen_tcp_and_http();
    test_zen_net6_ipv6_slaac_ndp_and_ping6();
    test_zen_mqtt_v311();
    test_zen_ws_rfc6455();
    test_zen_mdns_rfc6762();
    test_zen_httpd_and_ws_server();
    test_zen_tls_crypto_vectors();
    test_zen_tls13_handshake_and_https();
    test_zen_ble_hci_gap_scan_and_adv();
    test_zen_ble_gatt_server_and_nus();
    test_zen_ble_central_and_gatt_client();
    test_zen_kv_and_zen_fs();
    test_zen_ble_smp_crypto_pairing_and_bonding();
    test_zen_ota_streaming_verify_and_commit();
    test_zen_154_mac_and_6lowpan();

    printf("====================================================\n");
    printf("  ALL 31 UNIT TESTS PASSED SUCCESSFULLY! (100%%)     \n");
    printf("====================================================\n");
    return 0;
}
