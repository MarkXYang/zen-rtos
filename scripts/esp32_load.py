#!/usr/bin/env python3
"""
ZenRTOS ESP-WROOM-32 (ESP32 Xtensa LX6) ELF-to-0xE9 Image Builder & ROM SLIP Programmer
Zero external dependencies beyond Python stdlib (plus pyserial only when flashing).

Usage:
  1. Offline 0xE9 flashable image generation (used by `make esp32`):
       python3 scripts/esp32_load.py --image-only build/zen_rtos_esp32.elf build/zen_rtos_esp32.bin
  2. Program ESP32 SPI Flash at 0x1000 (default, persists across power cycles):
       python3 scripts/esp32_load.py /dev/ttyUSB0 build/zen_rtos_esp32.elf
  3. Direct IRAM/DRAM upload (no flash wear, boots immediately):
       python3 scripts/esp32_load.py /dev/ttyUSB0 build/zen_rtos_esp32.elf --ram
"""
import hashlib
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
ESP_SPI_SET_PARAMS = 0x0B
ESP_SPI_ATTACH     = 0x0D

ESP_CHECKSUM_MAGIC = 0xEF
ESP32_FLASH_OFFSET = 0x1000
ESP32_IROM_VADDR   = 0x400D0000
ESP32_IROM_PADDR   = 0x020000
ESP32_DROM_VADDR   = 0x3F400000
ESP32_DROM_PADDR   = 0x0A0000
BLOCK_SIZE         = 1024


def split_ram_and_xip_segments(segments):
    """Split PT_LOAD segments into ROM-bootable IRAM/DRAM segments and XIP IROM/DROM flash regions."""
    ram_segs = []
    xip_regions = []
    for addr, data in segments:
        if 0x400D0000 <= addr < 0x40400000:
            xip_regions.append((ESP32_IROM_PADDR + (addr - ESP32_IROM_VADDR), addr, data))
        elif 0x3F400000 <= addr < 0x3F800000:
            xip_regions.append((ESP32_DROM_PADDR + (addr - ESP32_DROM_VADDR), addr, data))
        else:
            ram_segs.append((addr, data))
    return ram_segs, xip_regions


def flash_region(ser, flash_offset: int, payload: bytes, label: str):
    """Erase and program a single raw region into ESP32 SPI Flash via ROM SLIP commands."""
    num_blocks = (len(payload) + BLOCK_SIZE - 1) // BLOCK_SIZE
    erase_size = ((len(payload) + 4095) // 4096) * 4096
    print(f"Programming {label}: {len(payload)} bytes at 0x{flash_offset:06X} ({num_blocks} blocks)...")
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


def build_esp32_flash_image(entry_addr: int, segments) -> bytes:
    """Build a valid ESP32 (chip_id=0x0000) 0xE9 multi-segment bootable image with SHA-256."""
    # Common 8-byte header: magic=0xE9, seg_cnt, spi_mode=DIO(2), spi_size=4MB(2)<<4|40MHz(0), entry
    hdr = struct.pack("<BBBBI", 0xE9, len(segments), 0x02, 0x20, entry_addr)
    # 16-byte ESP32 extended header: wp_pin=0xEE, chip_id=0x0000, hash_appended=1
    ext_hdr = bytearray(16)
    ext_hdr[0] = 0xEE
    ext_hdr[4] = 0x00
    ext_hdr[5] = 0x00
    ext_hdr[15] = 0x01

    img = bytearray(hdr) + ext_hdr
    chk = ESP_CHECKSUM_MAGIC

    for load_addr, seg_data in segments:
        img.extend(struct.pack("<II", load_addr, len(seg_data)))
        img.extend(seg_data)
        for b in seg_data:
            chk ^= b

    # Pad to 16-byte boundary minus 1 byte for XOR checksum
    pad_len = (16 - ((len(img) + 1) % 16)) % 16
    img.extend(b"\x00" * pad_len)
    img.append(chk)

    # Append 32-byte SHA-256 digest
    img.extend(hashlib.sha256(img).digest())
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


def send_cmd(ser, op: int, data: bytes, chk: int = 0, timeout: float = 2.0) -> bool:
    pkt = struct.pack("<BBHI", 0x00, op, len(data), chk) + data
    ser.write(slip_encode(pkt))
    t0 = time.time()
    while time.time() - t0 < timeout:
        resp = slip_read_packet(ser, timeout=0.5)
        if len(resp) >= 8 and resp[0] == 0x01 and resp[1] == op:
            status = resp[8] if len(resp) > 8 else 0
            return status == 0
    return False


def enter_download_mode(ser):
    """Classic ESP32 DevKit auto-reset sequence via DTR (GPIO0) & RTS (EN)."""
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
            time.sleep(0.05)
            ser.reset_input_buffer()
            return True
        time.sleep(0.1)
    return False


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == "--image-only":
        elf_path, out_path = sys.argv[2], sys.argv[3]
        entry, segs = parse_elf32_segments(elf_path)
        ram_segs, xip_regions = split_ram_and_xip_segments(segs)
        img = build_esp32_flash_image(entry, ram_segs)
        with open(out_path, "wb") as f:
            f.write(img)
        seg_desc = ", ".join(f"0x{a:08X} ({len(d)}B)" for a, d in ram_segs)
        xip_desc = ", ".join(f"flash 0x{p:06X}->0x{v:08X} ({len(d)}B)" for p, v, d in xip_regions)
        extra = f", xip=[{xip_desc}]" if xip_regions else ""
        print(f"Generated ESP32 0xE9 image: {out_path} ({len(img)}B, entry=0x{entry:08X}, segs=[{seg_desc}]{extra})")
        return

    import serial  # Deferred so --image-only requires zero third-party packages

    port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
    elf_path = sys.argv[2] if len(sys.argv) > 2 else "build/zen_rtos_esp32.elf"
    ram_mode = "--ram" in sys.argv

    entry, segs = parse_elf32_segments(elf_path)
    print(f"Opening {port} (115200 8N1) for ESP-WROOM-32...")
    ser = serial.Serial(port, 115200, timeout=0.1)
    enter_download_mode(ser)

    if not sync_rom(ser):
        print("ERROR: Failed to sync with ESP32 ROM bootloader. Hold BOOT button and retry.")
        sys.exit(1)
    print("Synced with ESP32 ROM bootloader!")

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
        print(f"Jumping to _start at 0x{entry:08X}...")
        send_cmd(ser, ESP_MEM_END, struct.pack("<II", 0, entry))
    else:
        ram_segs, xip_regions = split_ram_and_xip_segments(segs)
        img = build_esp32_flash_image(entry, ram_segs)
        print("Attaching SPI Flash...")
        if not send_cmd(ser, ESP_SPI_ATTACH, struct.pack("<II", 0, 0)):
            print("ERROR: ESP_SPI_ATTACH failed")
            sys.exit(1)
        # 4 MB SPI Flash parameters (64 KB blocks, 4 KB sectors, 256 B pages)
        send_cmd(ser, ESP_SPI_SET_PARAMS, struct.pack("<IIIIII", 0, 4 * 1024 * 1024, 65536, 4096, 256, 0xFFFF))
        flash_region(ser, ESP32_FLASH_OFFSET, img, "0xE9 Boot Image (IRAM+DRAM)")
        for paddr, vaddr, data in xip_regions:
            flash_region(ser, paddr, data, f"XIP 0x{vaddr:08X}")
        send_cmd(ser, ESP_FLASH_END, struct.pack("<I", 1))
        print("Flash programming complete! Hard-resetting ESP-WROOM-32...")
        hard_reset_to_flash(ser)

    ser.close()


if __name__ == "__main__":
    main()
