#!/usr/bin/env python3
"""Generate the variant that deko_output selects when the alpha test is off.

Removing that branch can permit early depth testing. Keep texture scaling
and any other discard operations intact.

usage: schnell.py in.glsl out.glsl
"""
import re, sys


def convert(s):
    a = s.index('  // Alpha test (RB_COLORCONTROL)')
    m = re.compile(r'  // Alpha test \(RB_COLORCONTROL\)[^\n]*\n'
                   r'  if \(alpha\.x > 0\.5\) \{\n[^{}]*?\n    if \(!pass\) discard;\n  \}\n').match(s, a)
    if not m:
        raise SystemExit('no alpha test')
    s = s[:a] + s[m.end():]
    body = s[s.index('void main()'):]
    if 'alpha.' in body:
        raise SystemExit('left over: ' + re.search(r'.*alpha\..*', body)[0])
    return s


if __name__ == '__main__':
    open(sys.argv[2], 'w').write(convert(open(sys.argv[1]).read()))
