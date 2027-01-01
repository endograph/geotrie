"""Derives three headers from core/tree.h: open.h (members public), nopre.h (no prefetch), only.h (no throw)."""
import re, sys
src, out = sys.argv[1:]
s = open(src).read()
s = s.replace('#pragma once', '').replace('template <int D> class Tree {', 'template <int D> struct Tree {').replace('\nprivate:', '\npublic:')
open(out + '/open.h', 'w').write(s)
open(out + '/only.h', 'w').write(re.sub(r'throw std::\w+\([^;]*\);', '__builtin_trap();', s))
n = s.replace('namespace core', 'namespace nopre').replace('CORE_', 'NOPRE_')
a = n.index('    template <class T> static NOPRE_INLINE void touch'); b = n.index('    struct Found', a)
open(out + '/nopre.h', 'w').write(n[:a] + '    template <class T> static NOPRE_INLINE void touch(const T*) {}\n' + n[b:])
