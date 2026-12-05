#!/usr/bin/env python3
"""
ZenRTOS ESP8266 / ESP-01S (Xtensa LX106) ELF-to-0xE9 Image Builder & ROM SLIP Programmer
Zero external dependencies beyond Python stdlib (plus pyserial only when flashing).

Usage:
  1. Offline 0xE9 flashable image generation (used by `make esp8266`):
       python3 scripts/esp8266_load.py --image-only build/zen_rtos_esp8266.elf build/zen_rtos_esp8266.bin
  2. Program ESP-01S 1 MB SPI Flash at 0x00000 (default, persists across power cycles):
       python3 scripts/esp8266_load.py /dev/ttyUSB0 build/zen_rtos_esp8266.elf
  3. Direct IRAM/DRAM upload (no flash wear, boots immediately):
       python3 scripts/esp8266_load.py /dev/ttyUSB0 build/zen_rtos_esp8266.elf --ram
"""
import struct
import sys
import time

ESP_FLASH_BEGIN    = 0x02
ESP_FLASH_DATA     = 0x03
ESP_FLASH_END      = 0x04
ESP_MEM_BEGIN      = 0x05
ESP_MEM_END        = 0x06
ESP_MEM_DATA       = 0x07
ESP_SYNC           = 0x08
ESP_READ_REG       = 0x0A

ESP_CHECKSUM_MAGIC   = 0xEF
ESP8266_CHIP_MAGIC   = 0xFFF0C101
ESP32_CHIP_MAGIC     = 0x00F01D83
ESP8266_FLASH_OFFSET = 0x00000
ESP8266_IROM_VADDR   = 0x40200000
BLOCK_SIZE           = 1024


def split_ram_and_xip_segments(segments):
    """Split PT_LOAD segments into ROM-bootable IRAM/DRAM segments and XIP IROM flash regions."""
    ram_segs = []
    xip_regions = []
    for addr, data in segments:
        if 0x40200000 <= addr < 0x40300000:
            xip_regions.append((addr - ESP8266_IROM_VADDR, addr, data))
        else:
            ram_segs.append((addr, data))
    return ram_segs, xip_regions


def flash_region(ser, flash_offset: int, payload: bytes, label: str):
    """Erase and program a single raw region into ESP8266 SPI Flash via ROM SLIP commands."""
    num_blocks = (len(payload) + BLOCK_SIZE - 1) // BLOCK_SIZE
    erase_size = ((len(payload) + 4095) // 4096) * 4096
    print(f"Programming {label}: {len(payload)} bytes at 0x{flash_offset:05X} ({num_blocks} blocks)...")
    begin_data = struct.pack("<IIII", erase_size, num_blocks, BLOCK_SIZE, flash_offset)
    if not send_cmd(ser, ESP_FLASH_BEGIN, begin_data, timeout=15.0):
        print(f"ERROR: ESP_FLASH_BEGIN failed for {label}")
        sys.exit(1)
    for seq in range(num_blocks):
        chunk = payload[seq * BLOCK_SIZE:(seq + 1) * BLOCK_SIZE]
        if len(chunk) < BLOCK_SIZE:
            chunk += b"\xFF" * (BLOCK_SIZE - len(chunk))
        chk = ESP_CHECKSUM_MAGIC
        for b in chunk:
            chk ^= b
        pkt = struct.pack("<IIII", len(chunk), seq, 0, 0) + chunk
        if not send_cmd(ser, ESP_FLASH_DATA, pkt, chk=chk, timeout=5.0):
            print(f"ERROR: ESP_FLASH_DATA failed for {label} at block {seq}")
            sys.exit(1)


def parse_elf32_segments(elf_path: str):
    """Parse little-endian ELF32 PT_LOAD segments (IRAM/DRAM) and entry point."""
    with open(elf_path, "rb") as f:
        data = f.read()

    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError(f"{elf_path} is not a valid little-endian ELF32 binary")

    e_entry, e_phoff = struct.unpack_from("<II", data, 24)
    e_phentsize, e_phnum = struct.unpack_from("<HH", data, 42)

    segments = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = \
            struct.unpack_from("<IIIIIIII", data, off)
        if p_type == 1 and p_filesz > 0:  # PT_LOAD
            seg_data = data[p_offset:p_offset + p_filesz]
            if len(seg_data) % 4 != 0:
                seg_data += b"\x00" * (4 - (len(seg_data) % 4))
            segments.append((p_vaddr, seg_data))

    if not segments:
        raise ValueError(f"No loadable PT_LOAD segments found in {elf_path}")
    return e_entry, segments


def build_esp8266_flash_image(entry_addr: int, segments) -> bytes:
    """Build a valid ESP8266 (ESP-01S) 0xE9 multi-segment bootable image.

    ESP8266 0xE9 header (8 bytes):
      - byte 0: 0xE9 magic
      - byte 1: segment count
      - byte 2: SPI mode = 0x03 (DOUT, universally compatible with ESP-01S PUYA/GD flash)
      - byte 3: SPI size/freq = 0x20 (1 MB / 8 Mbit << 4 | 40 MHz)
      - bytes 4..7: entry point address (little-endian u32)
    Followed by segments, zero padding to 16-byte boundary minus 1, and 1-byte XOR checksum.
    """
    hdr = struct.pack("<BBBBI", 0xE9, len(segments), 0x03, 0x20, entry_addr)
    img = bytearray(hdr)
    chk = ESP_CHECKSUM_MAGIC

    for load_addr, seg_data in segments:
        img.extend(struct.pack("<II", load_addr, len(seg_data)))
        img.extend(seg_data)
        for b in seg_data:
            chk ^= b

    pad_len = (16 - ((len(img) + 1) % 16)) % 16
    img.extend(b"\x00" * pad_len)
    img.append(chk)
    return bytes(img)


def slip_encode(pkt: bytes) -> bytes:
    out = bytearray([0xC0])
    for b in pkt:
        if b == 0xDB:
            out.extend([0xDB, 0xDD])
        elif b == 0xC0:
            out.extend([0xDB, 0xDC])
        else:
            out.append(b)
    out.append(0xC0)
    return bytes(out)


def slip_read_packet(ser, timeout: float = 1.0) -> bytes:
    t0 = time.time()
    in_pkt = False
    escape = False
    buf = bytearray()
    while time.time() - t0 < timeout:
        b = ser.read(1)
        if not b:
            continue
        c = b[0]
        if not in_pkt:
            if c == 0xC0:
                in_pkt = True
                buf.clear()
            continue
        if escape:
            if c == 0xDC:
                buf.append(0xC0)
            elif c == 0xDD:
                buf.append(0xDB)
            else:
                buf.append(c)
            escape = False
        elif c == 0xDB:
            escape = True
        elif c == 0xC0:
            if len(buf) > 0:
                return bytes(buf)
        else:
            buf.append(c)
    return b""


def send_cmd_resp(ser, op: int, data: bytes, chk: int = 0, timeout: float = 2.0):
    pkt = struct.pack("<BBHI", 0x00, op, len(data), chk) + data
    ser.write(slip_encode(pkt))
    t0 = time.time()
    while time.time() - t0 < timeout:
        resp = slip_read_packet(ser, timeout=0.5)
        if len(resp) >= 8 and resp[0] == 0x01 and resp[1] == op:
            status = resp[8] if len(resp) > 8 else 0
            val = struct.unpack_from("<I", resp, 4)[0]
            return status == 0, val
    return False, 0


def send_cmd(ser, op: int, data: bytes, chk: int = 0, timeout: float = 2.0) -> bool:
    ok, _ = send_cmd_resp(ser, op, data, chk=chk, timeout=timeout)
    return ok


def enter_download_mode(ser):
    """Auto-reset sequence via DTR (GPIO0) & RTS (RST) for auto-reset USB-UART adapters."""
    ser.dtr = False
    ser.rts = True
    time.sleep(0.1)
    ser.dtr = True
    ser.rts = False
    time.sleep(0.05)
    ser.dtr = False
    time.sleep(0.1)
    ser.reset_input_buffer()


def hard_reset_to_flash(ser):
    ser.dtr = False
    ser.rts = True
    time.sleep(0.05)
    ser.rts = False
    time.sleep(0.05)


def sync_rom(ser) -> bool:
    sync_payload = b"\x07\x07\x12\x20" + (b"\x55" * 32)
    for _ in range(10):
        if send_cmd(ser, ESP_SYNC, sync_payload, timeout=0.5):
            time.sleep(0.1)
            ser.reset_input_buffer()
            return True
        time.sleep(0.1)
    return False


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == "--image-only":
        elf_path, out_path = sys.argv[2], sys.argv[3]
        entry, segs = parse_elf32_segments(elf_path)
        ram_segs, xip_regions = split_ram_and_xip_segments(segs)
        img = build_esp8266_flash_image(entry, ram_segs)
        if xip_regions:
            end_off = max(p + len(d) for p, _v, d in xip_regions)
            flat = bytearray([0xFF] * max(len(img), end_off))
            flat[:len(img)] = img
            for flash_off, _vaddr, data in xip_regions:
                flat[flash_off:flash_off + len(data)] = data
            out_bytes = bytes(flat)
        else:
            out_bytes = img
        with open(out_path, "wb") as f:
            f.write(out_bytes)
        seg_desc = ", ".join(f"0x{a:08X} ({len(d)}B)" for a, d in ram_segs)
        xip_desc = ", ".join(f"flash 0x{p:05X}->0x{v:08X} ({len(d)}B)" for p, v, d in xip_regions)
        extra = f", xip=[{xip_desc}]" if xip_regions else ""
        print(f"Generated ESP8266 0xE9 image: {out_path} ({len(out_bytes)}B, entry=0x{entry:08X}, segs=[{seg_desc}]{extra})")
        return

    import serial  # Deferred so --image-only requires zero third-party packages

    port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
    elf_path = sys.argv[2] if len(sys.argv) > 2 else "build/zen_rtos_esp8266.elf"
    ram_mode = "--ram" in sys.argv

    entry, segs = parse_elf32_segments(elf_path)
    print(f"Opening {port} (115200 8N1) for ESP8266 / ESP-01S...")
    ser = serial.Serial(port, 115200, timeout=0.1)
    enter_download_mode(ser)

    if not sync_rom(ser):
        print("ERROR: Failed to sync with ESP8266 ROM bootloader.")
        print("       Ensure GPIO0 is pulled LOW during reset/power-on and retry.")
        sys.exit(1)

    ok, magic = send_cmd_resp(ser, ESP_READ_REG, struct.pack("<I", 0x40001000), timeout=1.0)
    if ok and magic != ESP8266_CHIP_MAGIC:
        chip_hint = "ESP32" if magic == ESP32_CHIP_MAGIC else f"unknown chip (0x{magic:08X})"
        print(f"ERROR: {port} is connected to {chip_hint}, not ESP8266 (expected 0x{ESP8266_CHIP_MAGIC:08X})!")
        print("       Pass the ESP8266 port, e.g.: make flash-esp8266 ESP8266_PORT=/dev/ttyUSB1")
        ser.close()
        sys.exit(1)
    print(f"Synced with ESP8266 ROM bootloader! (magic=0x{magic:08X})")

    if ram_mode:
        for load_addr, seg_data in segs:
            num_blocks = (len(seg_data) + BLOCK_SIZE - 1) // BLOCK_SIZE
            print(f"Uploading RAM segment 0x{load_addr:08X} ({len(seg_data)} bytes, {num_blocks} blocks)...")
            begin_data = struct.pack("<IIII", len(seg_data), num_blocks, BLOCK_SIZE, load_addr)
            if not send_cmd(ser, ESP_MEM_BEGIN, begin_data):
                print("ERROR: ESP_MEM_BEGIN failed")
                sys.exit(1)
            for seq in range(num_blocks):
                chunk = seg_data[seq * BLOCK_SIZE:(seq + 1) * BLOCK_SIZE]
                chk = ESP_CHECKSUM_MAGIC
                for b in chunk:
                    chk ^= b
                pkt = struct.pack("<IIII", len(chunk), seq, 0, 0) + chunk
                if not send_cmd(ser, ESP_MEM_DATA, pkt, chk=chk):
                    print(f"ERROR: ESP_MEM_DATA failed at block {seq}")
                    sys.exit(1)

        print(f"Executing ZenRTOS in IRAM at 0x{entry:08X}...")
        send_cmd(ser, ESP_MEM_END, struct.pack("<II", 0, entry), timeout=1.0)
        ser.close()
        print("Done! Open `make shell-esp8266` to interact with zensh>.")
        return

    # Flash programming mode: write ESP8266 0xE9 boot image @ 0x00000 + any XIP IROM regions
    ram_segs, xip_regions = split_ram_and_xip_segments(segs)
    img = build_esp8266_flash_image(entry, ram_segs)
    flash_region(ser, ESP8266_FLASH_OFFSET, img, "ESP8266 0xE9 boot image")
    for flash_off, vaddr, data in xip_regions:
        flash_region(ser, flash_off, data, f"XIP IROM (0x{vaddr:08X})")

    send_cmd(ser, ESP_FLASH_END, struct.pack("<I", 1), timeout=1.0)
    hard_reset_to_flash(ser)
    ser.close()
    print("Flash complete! Resetting ESP-01S (ensure GPIO0 is HIGH / floating to boot from flash).")
    print("Open `make shell-esp8266` to interact with zensh>.")


if __name__ == "__main__":
    main()
