"""Verify the column networks by the 0-1 principle and emit networks.h."""
N = {
 8: "0,2 1,3 4,6 5,7 0,4 1,5 2,6 3,7 0,1 2,3 4,5 6,7 2,4 3,5 1,4 3,6 1,2 3,4 5,6",
 12: "0,8 1,7 2,6 3,11 4,10 5,9 0,1 2,5 3,4 6,9 7,8 10,11 0,2 1,6 5,10 9,11 0,3 1,2 4,6 5,7 8,11 9,10 "
     "1,4 3,5 6,8 7,10 1,3 2,5 6,9 8,10 2,3 4,5 6,7 8,9 4,6 5,7 3,4 5,6 7,8",
 16: "0,13 1,12 2,15 3,14 4,8 5,6 7,11 9,10 0,5 1,7 2,9 3,4 6,13 8,14 10,15 11,12 0,1 2,3 4,5 6,8 7,9 10,11 12,13 14,15 "
     "0,2 1,3 4,10 5,11 6,7 8,9 12,14 13,15 1,2 3,12 4,6 5,7 8,10 9,11 13,14 1,4 2,6 5,8 7,10 9,13 11,14 "
     "2,4 3,6 9,12 11,13 3,5 6,8 7,9 10,12 3,4 5,6 7,8 9,10 11,12 6,7 8,9",
}
print("#pragma once\n// Generated and verified by networks.py. Do not edit.")
print("template<int R> ATLAS_INLINE void columns(V* k) {")
for i, (n, text) in enumerate(N.items()):
    pairs = [tuple(map(int, p.split(','))) for p in text.split()]
    # One big-integer bit per 0-1 input: all 2^n cases at once.
    full = (1 << (1 << n)) - 1
    w = [full // ((1 << (1 << b)) + 1) << (1 << b) for b in range(n)]
    for a, b in pairs:
        w[a], w[b] = w[a] & w[b], w[a] | w[b]
    assert all(w[j] & ~w[j + 1] == 0 for j in range(n - 1)), n
    print(f"    {'else ' if i else ''}if constexpr (R == {n}) {{ // {len(pairs)} exchanges")
    for j in range(0, len(pairs), 8):
        print("        " + " ".join(f"cx(k[{a}],k[{b}]);" for a, b in pairs[j:j + 8]))
    print("    }")
print("}")
