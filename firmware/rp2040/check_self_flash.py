#!/usr/bin/env python3
"""Offline ELF audit for RP self-flash RAM closure and its gated application entry.

Checks actual linked RAM code, branches/returns, ROM-only indirect-call shape,
identity retention, and static SRAM upper-bound against this build's image.
It does not prove runtime heap peaks or power-loss recovery.
"""
import argparse
from pathlib import Path
import re
import subprocess


def audit(elf: Path, binary: Path, gated_entry: bool = False) -> dict:
    nm = subprocess.run(['arm-none-eabi-nm', '-n', '-S', str(elf)],
                        check=True, capture_output=True, text=True).stdout
    symbols = {}
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) in (3, 4):
            try:
                symbols[parts[-1]] = (int(parts[0], 16), int(parts[1], 16) if len(parts) == 4 else 0)
            except ValueError:
                pass
    start, size = symbols['rp_self_flash_tail']
    if not (0x20000000 <= start < start+size <= 0x20040000):
        raise ValueError('self-flash tail is not completely in SRAM')
    listing = subprocess.run(['arm-none-eabi-objdump', '-d', '--disassemble=rp_self_flash_tail', str(elf)],
                             check=True, capture_output=True, text=True).stdout
    indirect = 0
    for line in listing.splitlines():
        match = re.match(r'\s*([0-9a-f]+):\s+(?:[0-9a-f]{8}|[0-9a-f]{4}(?:\s+[0-9a-f]{4})?)\s+([.a-z][a-z0-9.]*)\s*(.*)', line)
        if not match:
            continue
        address, instruction, operands = int(match[1], 16), match[2], match[3]
        if not start <= address < start+size:
            raise ValueError('disassembly escaped tail symbol')
        if instruction == 'blx':
            if not re.fullmatch(r'r\d+', operands.strip()):
                raise ValueError('tail contains an unvalidated non-register call')
            indirect += 1  # Runtime execute validates every ROM table pointer before entry.
        elif instruction in ('bl', 'bl.w'):
            raise ValueError('tail contains a direct helper call; closure must be ROM table only')
        elif instruction.startswith('b') and instruction not in ('bic', 'bics'):
            target = re.match(r'([0-9a-f]+)\s', operands)
            if target and not start <= int(target[1], 16) < start+size:
                raise ValueError('tail branches outside its RAM closure')
            if instruction == 'bx':
                raise ValueError('tail contains an indirect return/jump')
        if instruction.startswith('pop') and 'pc' in operands:
            raise ValueError('tail returns to an overwritten caller')
        if instruction.startswith('mov') and re.match(r'pc\s*,', operands):
            raise ValueError('tail writes a return address to PC')
        if instruction.startswith('ldr') and re.match(r'pc\s*,', operands):
            raise ValueError('tail loads an uncontrolled PC')
        if instruction == '.word':
            value = re.match(r'0x([0-9a-f]+)', operands)
            if value and 0x10000000 <= int(value[1], 16) < 0x20000000 and int(value[1], 16) != 0x10000000:
                raise ValueError('tail literal references old XIP data/code')
    if indirect != 7:
        raise ValueError('expected six validated ROM flash calls plus the ROM recovery call')
    image = binary.read_bytes()
    if b'PK_RF_FRONTEND=v5\0' not in image:
        raise ValueError('linked V5 build identity is absent')
    physical = (len(image)+255) & ~255
    erase = (len(image)+4095) & ~4095
    static_end = symbols['__bss_end__'][0]
    main_ram_upper_bound = 0x20040000-static_end
    if physical+255 > main_ram_upper_bound:
        raise ValueError('this image cannot fit in remaining static main SRAM')
    # Foundation mode forbids callers; integrated mode admits exactly the one
    # real controller backend proven by dispatcher tests, never arbitrary callers.
    full_listing = subprocess.run(['arm-none-eabi-objdump', '-d', str(elf)],
                                 check=True, capture_output=True, text=True).stdout
    current = None
    callers = []
    for line in full_listing.splitlines():
        label = re.match(r'^[0-9a-f]+ <([^>]+)>:', line)
        if label:
            current = label[1]
        if re.search(r'\b(?:bl|b)(?:\.[nw])?\s+[0-9a-f]+\s+<rp_self_flash_execute>', line):
            callers.append(current)
    if gated_entry:
        if callers != ['fw_rp_execute']:
            raise ValueError('execute must have exactly the validated fw_rp_execute caller')
        wrapper = subprocess.run(['arm-none-eabi-objdump', '-d', '--disassemble=fw_rp_execute', str(elf)],
                                 check=True, capture_output=True, text=True).stdout
        if '<p4_link_tx_flush>' not in wrapper or wrapper.index('<p4_link_tx_flush>') > wrapper.index('<rp_self_flash_execute>'):
            raise ValueError('gated execution caller does not drain UART before entry')
    elif callers:
        raise ValueError('foundation execute acquired an application caller before update gating')
    return {'tail_bytes': size, 'logical_bytes': len(image), 'program_bytes': physical,
            'erase_bytes': erase, 'static_main_ram_upper_bound': main_ram_upper_bound,
            'buffer_with_alignment_bytes': physical+255,
            'limitation': 'static fit only; runtime allocation peaks and actual flash/USB recovery remain untested'}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--gated-entry', action='store_true', help='Require the one integrated transfer execution caller')
    args = parser.parse_args()
    print(audit(args.elf, args.binary, args.gated_entry))


if __name__ == '__main__':
    main()
