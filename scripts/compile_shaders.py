#!/usr/bin/env python3
"""Compile GLSL shaders to SPIR-V and emit embedded C++ header src/render/shaders_spv.h."""
import os
import shutil
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), '..'))
SHADERS = [
    ('kWorldVertSpv', os.path.join(ROOT, 'shaders', 'world.vert')),
    ('kWorldFragSpv', os.path.join(ROOT, 'shaders', 'world.frag')),
    ('kFxVertSpv', os.path.join(ROOT, 'shaders', 'fx.vert')),
    ('kFxFragSpv', os.path.join(ROOT, 'shaders', 'fx.frag')),
    ('kHudVertSpv', os.path.join(ROOT, 'shaders', 'hud.vert')),
    ('kHudFragSpv', os.path.join(ROOT, 'shaders', 'hud.frag')),
]
OUT_HEADER = os.path.join(ROOT, 'src', 'render', 'shaders_spv.h')


def find_glslc():
    p = shutil.which('glslc')
    if p:
        return p
    ndk = os.path.expanduser('~/Android/Sdk/ndk')
    if os.path.isdir(ndk):
        for ver in sorted(os.listdir(ndk), reverse=True):
            cand = os.path.join(ndk, ver, 'shader-tools', 'linux-x86_64', 'glslc')
            if os.path.isfile(cand) and os.access(cand, os.X_OK):
                return cand
    raise RuntimeError('glslc not found in PATH or ~/Android/Sdk/ndk')


def main():
    glslc = find_glslc()
    os.makedirs(os.path.join(ROOT, 'build', 'spv'), exist_ok=True)
    lines = [
        '#pragma once',
        '#include <cstdint>',
        '',
        'namespace im {',
        '',
    ]
    for sym, src in SHADERS:
        spv_path = os.path.join(ROOT, 'build', 'spv', os.path.basename(src) + '.spv')
        subprocess.run([glslc, '-O', src, '-o', spv_path], check=True)
        data = open(spv_path, 'rb').read()
        assert len(data) % 4 == 0
        words = [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]
        lines.append(f'inline constexpr uint32_t {sym}[] = {{')
        for i in range(0, len(words), 8):
            chunk = ', '.join(f'0x{w:08x}u' for w in words[i:i + 8])
            lines.append(f'    {chunk},')
        lines.append('};')
        lines.append('')
    lines.append('}  // namespace im')
    lines.append('')
    with open(OUT_HEADER, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))
    print(f'Wrote {OUT_HEADER} using {glslc}')


if __name__ == '__main__':
    main()
