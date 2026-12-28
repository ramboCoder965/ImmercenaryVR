#!/usr/bin/env python3
"""Export rich 3DO AIF metadata (sections, discovered functions, symbols, globals,
Portfolio SWIs & folio vector slots) as JSON for Ghidra 12.2 Headless decompilation.

Uses 3dokit (aif, recomp.discover, portfolio) + pc-immercenary's symbol tables.
"""
import argparse
import importlib
import json
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), '..', '..'))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, 'tools'))

aif_mod = importlib.import_module('3dokit.aif')
discover_mod = importlib.import_module('3dokit.recomp.discover')
portfolio_mod = importlib.import_module('3dokit.portfolio')


def load_sym_file(path):
    """Parse tools/p.sym or tools/p1e.sym -> {addr: name}."""
    syms = {}
    if not path or not os.path.exists(path):
        return syms
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.split('#', 1)[0].strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) >= 2:
                try:
                    addr = int(parts[0], 16)
                    name = re.sub(r'[^A-Za-z0-9_]', '_', parts[1])
                    if name and name[0].isdigit():
                        name = 'fn_' + name
                    syms[addr] = name
                except ValueError:
                    pass
    return syms


# Key known data globals in `p` from docs/06-code-map.md & docs/18-the-save-game.md
KNOWN_P_GLOBALS = {
    0x057b0c: 'g_KernelBase',
    0x057d0c: 'g_DOAsysRecord',
    0x057d14: 'g_DOAsysArtPtrs',
    0x057d88: 'g_LakePalettes',
    0x057db4: 'g_WorldFileBase',
    0x057f00: 'g_NearRadarCCB',
    0x057f04: 'g_FarRadarCCB',
    0x05803c: 'g_PlayerSpeed',
    0x05804c: 'g_CheatMasks',
    0x0581d4: 'g_FloorFadePIXC',
    0x058274: 'g_PlayerStrideTable',
    0x0582a4: 'g_HeadBobTable',
    0x0582cc: 'g_AllCels',
    0x058434: 'g_WorldMinX',
    0x058438: 'g_WorldMaxY',
    0x05843c: 'g_WorldMaxX',
    0x058440: 'g_WorldMinY',
    0x058444: 'g_WorldCellW',
    0x058448: 'g_WorldCellH',
    0x05857c: 'g_CharAnimCount',
    0x0585c8: 'g_CharAnims',
    0x05862c: 'g_LiveRithmShapes',
    0x058634: 'g_WantRithmShapes',
    0x058640: 'g_CharNames',
    0x058a18: 'g_CameraHeight',
    0x058a40: 'g_DrawDistance',
    0x058b94: 'g_PlayerForwardStep',
    0x058b98: 'g_PlayerTurnRate',
    0x058ba0: 'g_HeadBobPhase',
    0x058bac: 'g_FrameDeltaTicks',
    0x058bb4: 'g_CityPowerWord',
    0x058bc0: 'g_FadeStep',
    0x058bd4: 'g_FloorTileMapCel',
    0x058f50: 'g_ShellComm',
    0x058fd4: 'g_WeaponNames',
    0x0590f4: 'g_ATan2FineTable',
    0x0594fc: 'g_SineTable',
    0x05d540: 'g_RngTable',
    0x05fa68: 'g_FloorTileCels',
    0x060170: 'g_HomeBoxes',
    0x060adc: 'g_DOAField',
    0x062680: 'g_ItemSpawns',
    0x069474: 'g_PropCount',
    0x069478: 'g_Props',
    0x06b220: 'g_CharacterListAnchor',
    0x06b22c: 'g_VisibleCount',
    0x06b230: 'g_VisibleList',
    0x06bed0: 'g_Camera',
    0x06bf48: 'g_RenderFlags',
    0x07b6e0: 'g_ObjectAnims',
    0x07b758: 'g_ObjectRecords',
    0x07bac8: 'g_WorldVertices',
    0x080ec0: 'g_CamVertices',
    0x0862b8: 'g_StaticObjectCels',
    0x08988c: 'g_SpatialGrid',
    0x089c90: 'g_Crowds',
    0x089d40: 'g_SaveState',
    0x08a1ec: 'g_Projectiles',
    0x08b8ec: 'g_HorizonFine8_8',
    0x08bb2c: 'g_HorizonCoarse8_8',
    0x08c16c: 'g_ReciprocalTable',
    0x08db34: 'g_FloorLatticeModel',
    0x08e334: 'g_FloorLatticeCam',
    0x08eb34: 'g_FloorLatticeScreen',
    0x08f334: 'g_HorizonTable',
}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('binary', help='Path to 3DO AIF executable (e.g. extracted/p)')
    ap.add_argument('--name', required=True, help='Program short name (p, p1e, launchme, ...)')
    ap.add_argument('--sym', default=None, help='Optional symbol file (tools/p.sym or tools/p1e.sym)')
    ap.add_argument('-o', '--out', required=True, help='Output JSON path')
    args = ap.parse_args()

    aif = aif_mod.AIF(args.binary)
    prog = discover_mod.Program(args.binary)
    syms = load_sym_file(args.sym)

    # Collect Portfolio OS SWIs & folio wrapper function names via 3dokit.portfolio.Surface
    comments = {}
    folio_fn_names = {}
    try:
        surf = portfolio_mod.Surface(args.binary)
        for swi_num, sites in surf.swis.items():
            label = portfolio_mod.swi_label(swi_num) or f'0x{swi_num:05x}'
            for site in sites:
                comments[f'0x{site:08x}'] = f'SWI {label}'
        for folio, slots in surf.vectors.items():
            for slot, wrappers in slots.items():
                label = portfolio_mod.slot_label(folio, slot) or f'{folio}_slot_{abs(slot)}'
                clean = re.sub(r'[^A-Za-z0-9_]', '_', label.split('(')[0].split('/')[0].strip()).strip('_')
                for w in wrappers:
                    folio_fn_names[w] = f'pf_{folio}_{clean}' if clean else f'pf_{folio}_slot_{abs(slot)}'
                    comments[f'0x{w:08x}'] = f'FOLIO {folio} {slot}: {label}'
    except Exception as exc:
        print(f'note: portfolio annotation skipped ({exc})', file=sys.stderr)

    # Collect functions from 3dokit.recomp.discover
    used_names = set()
    functions = []
    for addr in sorted(prog.funcs):
        fn = prog.funcs[addr]
        name = syms.get(addr) or folio_fn_names.get(addr) or (fn.name if fn.name else f'fn_{addr:06x}')
        name = re.sub(r'[^A-Za-z0-9_]', '_', name)
        if name[0].isdigit():
            name = 'fn_' + name
        if name in used_names:
            name = f'{name}_{addr:06x}'
        used_names.add(name)
        functions.append({
            'addr': addr,
            'name': name,
            'insns': len(fn.code),
        })

    globals_map = {}
    if args.name == 'p':
        for addr, name in KNOWN_P_GLOBALS.items():
            globals_map[f'0x{addr:08x}'] = name
    elif args.name == 'p1e':
        globals_map['0x06ea04'] = 'g_SaveState'

    meta = {
        'name': args.name,
        'file_size': len(aif.d),
        'ro_size': aif.ro,
        'rw_size': aif.rw,
        'bss_size': aif.bss,
        'bss_start': aif.ro + aif.rw,
        'entry': aif.entry,
        'functions': functions,
        'globals': globals_map,
        'comments': comments,
    }

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, 'w', encoding='utf-8') as f:
        json.dump(meta, f, indent=2)
    print(f'{args.out}: {len(functions)} functions, {len(globals_map)} globals, '
          f'RO=0x{aif.ro:x} RW=0x{aif.rw:x} BSS=0x{aif.bss:x}')


if __name__ == '__main__':
    main()
