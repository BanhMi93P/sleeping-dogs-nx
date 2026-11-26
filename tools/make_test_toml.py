#!/usr/bin/env python3
"""Write a test toml from a package toml plus `--set key=value` overrides.

  python tools/make_test_toml.py --base app/sleeping_dogs_switch_defaults.toml --out out/emu_test.toml \
         --set banjo_renderer='"renut"'
"""
import argparse
import os
import re


def apply_overrides(text, kv_pairs):
    lines = text.splitlines()
    for k, v in kv_pairs.items():
        pat = re.compile(rf'^\s*{re.escape(k)}\s*=')
        replaced = False
        for i, l in enumerate(lines):
            if pat.match(l):
                lines[i] = f'{k} = {v}'
                replaced = True
                break
        if not replaced:
            insert_at = len(lines)
            for i, l in enumerate(lines):
                if l.strip().startswith('['):
                    insert_at = i
                    break
            lines.insert(insert_at, f'{k} = {v}')
    return '\n'.join(lines) + '\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--set', action='append', default=[], help='key=value (TOML value; strings quoted)')
    a = ap.parse_args()
    text = open(a.base, encoding='utf-8').read()
    keys = {}
    for kv in a.set:
        k, v = kv.split('=', 1)
        keys[k.strip()] = v.strip()
    text = apply_overrides(text, keys)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    open(a.out, 'w', encoding='utf-8', newline='\n').write(text)
    print(f'{a.out}: {len(keys)} keys set')


if __name__ == '__main__':
    main()
