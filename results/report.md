
## ocean, 1,000,000 places, 1 seed(s)

| | Bytes per place | Build |
|---|---:|---:|
| GeoTrie | 14.1 | 63 ms |
| GeoTrie frozen | 6.1 | 65 ms |
| dense grid | 20.0 | 68 ms |
| hash grid | 47.6 | 113 ms |
| flat keys | 12.0 | 59 ms |
| flat keys 4 cells untested | 12.0 | 59 ms |
| packed R-tree | 13.1 | 93 ms |
| full scan | 8.0 | 4 ms |
| SQLite R-tree | 59.0 | 3,802 ms |
| original on LevelDB | 26.3 | 1,529 ms |
| LevelDB binary keys | 21.6 | 1,124 ms |

| Area | Engine | p50 | p99 | Warm mean | Places wanted | Rows read per wanted | Returned per wanted |
|---|---|---:|---:|---:|---:|---:|---:|
| place 50 m | GeoTrie | 125 ns | 375 ns | 77 ns | 1.00 | 182 | 1.00 |
| place 50 m | GeoTrie frozen | 125 ns | 291 ns | 77 ns | 1.00 | 182 | 1.00 |
| place 50 m | dense grid | 41 ns | 125 ns | 15 ns | 1.00 | 1.64 | 1.00 |
| place 50 m | hash grid | 41 ns | 125 ns | 18 ns | 1.00 | 1.15 | 1.00 |
| place 50 m | flat keys | 208 ns | 500 ns | 110 ns | 1.00 | 1.00 | 1.00 |
| place 50 m | flat keys 4 cells untested | 208 ns | 417 ns | 112 ns | 1.00 | 1.00 | 1.00 |
| place 50 m | packed R-tree | 125 ns | 291 ns | 94 ns | 1.00 | 21 | 1.00 |
| place 50 m | full scan | 117 us | 142 us | 128 us | 1.00 | 1,000,000 | 1.00 |
| place 50 m | SQLite R-tree | 4.3 us | 9.3 us | 3.1 us | 1.00 |  | 1.00 |
| place 50 m | original on LevelDB | 1.9 us | 4.9 us | 1.3 us | 1.00 | 1.00 | 1.00 |
| place 50 m | LevelDB binary keys | 3.8 us | 6.2 us | 2.5 us | 1.00 | 1.00 | 1.00 |
| place 200 m | GeoTrie | 167 ns | 542 ns | 83 ns | 1.00 | 181 | 1.00 |
| place 200 m | GeoTrie frozen | 208 ns | 583 ns | 79 ns | 1.00 | 181 | 1.00 |
| place 200 m | dense grid | 42 ns | 250 ns | 17 ns | 1.00 | 1.65 | 1.00 |
| place 200 m | hash grid | 83 ns | 333 ns | 20 ns | 1.00 | 1.17 | 1.00 |
| place 200 m | flat keys | 542 ns | 1.3 us | 135 ns | 1.00 | 1.00 | 1.00 |
| place 200 m | flat keys 4 cells untested | 541 ns | 1.2 us | 137 ns | 1.00 | 1.00 | 1.00 |
| place 200 m | packed R-tree | 250 ns | 542 ns | 98 ns | 1.00 | 21 | 1.00 |
| place 200 m | full scan | 119 us | 126 us | 182 us | 1.00 | 1,000,000 | 1.00 |
| place 200 m | SQLite R-tree | 4.3 us | 9.1 us | 3.2 us | 1.00 |  | 1.00 |
| place 200 m | original on LevelDB | 2.0 us | 7.2 us | 1.5 us | 1.00 | 1.00 | 1.00 |
| place 200 m | LevelDB binary keys | 3.3 us | 6.9 us | 2.6 us | 1.00 | 1.00 | 1.00 |
| place 500 m | GeoTrie | 125 ns | 459 ns | 78 ns | 1.00 | 183 | 1.01 |
| place 500 m | GeoTrie frozen | 166 ns | 500 ns | 76 ns | 1.00 | 183 | 1.01 |
| place 500 m | dense grid | 42 ns | 208 ns | 15 ns | 1.00 | 1.69 | 1.00 |
| place 500 m | hash grid | 83 ns | 333 ns | 22 ns | 1.00 | 1.19 | 1.00 |
| place 500 m | flat keys | 458 ns | 1000 ns | 133 ns | 1.00 | 1.02 | 1.00 |
| place 500 m | flat keys 4 cells untested | 375 ns | 875 ns | 137 ns | 1.00 | 1.02 | 1.02 |
| place 500 m | packed R-tree | 208 ns | 500 ns | 94 ns | 1.00 | 21 | 1.00 |
| place 500 m | full scan | 118 us | 201 us | 119 us | 1.00 | 1,000,000 | 1.00 |
| place 500 m | SQLite R-tree | 4.3 us | 11.8 us | 3.3 us | 1.00 |  | 1.00 |
| place 500 m | original on LevelDB | 2.5 us | 5.3 us | 1.9 us | 1.00 | 1.02 | 1.02 |
| place 500 m | LevelDB binary keys | 3.5 us | 7.8 us | 2.9 us | 1.00 | 1.00 | 1.00 |
| place 2,000 m | GeoTrie | 167 ns | 583 ns | 83 ns | 1.00 | 182 | 1.04 |
| place 2,000 m | GeoTrie frozen | 167 ns | 542 ns | 78 ns | 1.00 | 182 | 1.04 |
| place 2,000 m | dense grid | 42 ns | 208 ns | 18 ns | 1.00 | 1.91 | 1.00 |
| place 2,000 m | hash grid | 125 ns | 375 ns | 40 ns | 1.00 | 1.28 | 1.00 |
| place 2,000 m | flat keys | 542 ns | 1.2 us | 152 ns | 1.00 | 1.20 | 1.00 |
| place 2,000 m | flat keys 4 cells untested | 542 ns | 1.1 us | 163 ns | 1.00 | 1.20 | 1.20 |
| place 2,000 m | packed R-tree | 250 ns | 583 ns | 100 ns | 1.00 | 22 | 1.00 |
| place 2,000 m | full scan | 119 us | 131 us | 120 us | 1.00 | 970,874 | 1.00 |
| place 2,000 m | SQLite R-tree | 4.4 us | 13.0 us | 3.3 us | 1.00 |  | 1.00 |
| place 2,000 m | original on LevelDB | 2.5 us | 6.7 us | 1.9 us | 1.00 | 1.24 | 1.24 |
| place 2,000 m | LevelDB binary keys | 3.5 us | 6.1 us | 2.8 us | 1.00 | 1.04 | 1.00 |
| place 10,000 m | GeoTrie | 208 ns | 542 ns | 89 ns | 1.60 | 127 | 1.17 |
| place 10,000 m | GeoTrie frozen | 167 ns | 459 ns | 86 ns | 1.60 | 127 | 1.17 |
| place 10,000 m | dense grid | 125 ns | 291 ns | 30 ns | 1.60 | 2.34 | 1.09 |
| place 10,000 m | hash grid | 417 ns | 1.4 us | 157 ns | 1.60 | 1.59 | 1.09 |
| place 10,000 m | flat keys | 625 ns | 1.5 us | 215 ns | 1.60 | 6.49 | 1.09 |
| place 10,000 m | flat keys 4 cells untested | 625 ns | 1.5 us | 206 ns | 1.60 | 6.49 | 6.49 |
| place 10,000 m | packed R-tree | 250 ns | 625 ns | 109 ns | 1.60 | 16 | 1.09 |
| place 10,000 m | full scan | 118 us | 275 us | 127 us | 1.60 | 613,497 | 1.08 |
| place 10,000 m | SQLite R-tree | 4.7 us | 9.8 us | 3.6 us | 1.60 |  | 1.08 |
| place 10,000 m | original on LevelDB | 3.0 us | 11.5 us | 2.7 us | 1.60 | 18 | 18 |
| place 10,000 m | LevelDB binary keys | 2.9 us | 5.7 us | 2.2 us | 1.60 | 1.82 | 1.08 |
| anywhere 500 m | GeoTrie | 83 ns | 459 ns | 60 ns | 0.00 | 181,172 | 8.00 |
| anywhere 500 m | GeoTrie frozen | 42 ns | 292 ns | 60 ns | 0.00 | 181,172 | 8.00 |
| anywhere 500 m | dense grid | 1 ns | 167 ns | 13 ns | 0.00 | 690 | 2.00 |
| anywhere 500 m | hash grid | 1 ns | 209 ns | 17 ns | 0.00 | 158 | 2.00 |
| anywhere 500 m | flat keys | 208 ns | 584 ns | 93 ns | 0.00 | 10 | 2.00 |
| anywhere 500 m | flat keys 4 cells untested | 166 ns | 417 ns | 89 ns | 0.00 | 10 | 10 |
| anywhere 500 m | packed R-tree | 83 ns | 292 ns | 70 ns | 0.00 | 17,536 | 2.00 |
| anywhere 500 m | full scan | 120 us | 132 us | 120 us | 0.00 | 200,000,000 | 1.00 |
| anywhere 500 m | SQLite R-tree | 4.1 us | 9.2 us | 3.1 us | 0.00 |  | 1.00 |
| anywhere 500 m | original on LevelDB | 2.8 us | 8.2 us | 1.9 us | 0.00 | 1.00 | 1.00 |
| anywhere 500 m | LevelDB binary keys | 3.9 us | 7.9 us | 2.8 us | 0.00 | 1.00 | 1.00 |
| anywhere 5,000 m | GeoTrie | 84 ns | 417 ns | 66 ns | 0.10 | 1,441 | 1.75 |
| anywhere 5,000 m | GeoTrie frozen | 83 ns | 417 ns | 66 ns | 0.10 | 1,441 | 1.75 |
| anywhere 5,000 m | dense grid | 41 ns | 209 ns | 18 ns | 0.10 | 11 | 1.29 |
| anywhere 5,000 m | hash grid | 166 ns | 583 ns | 62 ns | 0.10 | 4.83 | 1.29 |
| anywhere 5,000 m | flat keys | 375 ns | 1000 ns | 154 ns | 0.10 | 19 | 1.29 |
| anywhere 5,000 m | flat keys 4 cells untested | 333 ns | 916 ns | 147 ns | 0.10 | 19 | 19 |
| anywhere 5,000 m | packed R-tree | 167 ns | 417 ns | 71 ns | 0.10 | 156 | 1.29 |
| anywhere 5,000 m | full scan | 118 us | 131 us | 125 us | 0.10 | 8,333,333 | 1.12 |
| anywhere 5,000 m | SQLite R-tree | 4.3 us | 9.4 us | 3.1 us | 0.10 |  | 1.12 |
| anywhere 5,000 m | original on LevelDB | 2.3 us | 13.8 us | 2.0 us | 0.10 | 70 | 70 |
| anywhere 5,000 m | LevelDB binary keys | 2.6 us | 5.5 us | 2.0 us | 0.10 | 3.54 | 1.12 |
| parallel 100 m | GeoTrie | 4.0 us | 8.1 us | 2.5 us | 6.90 | 1,598 | 7.04 |
| parallel 100 m | GeoTrie frozen | 3.8 us | 8.7 us | 2.4 us | 6.90 | 1,598 | 7.04 |
| parallel 100 m | dense grid | 666 ns | 1.2 us | 227 ns | 6.90 | 177 | 1.00 |
| parallel 100 m | hash grid | 54.7 us | 114 us | 39.8 us | 6.90 | 87 | 1.00 |
| parallel 100 m | flat keys | 373 us | 376 us | 373 us | 6.90 | 144,092 | 1.00 |
| parallel 100 m | flat keys 4 cells untested | 54.3 us | 89.5 us | 54.4 us | 6.90 | 144,092 | 144,092 |
| parallel 100 m | packed R-tree | 6.5 us | 14.1 us | 3.0 us | 6.90 | 675 | 1.00 |
| parallel 100 m | full scan | 118 us | 127 us | 120 us | 6.90 | 144,092 | 1.00 |
| parallel 100 m | SQLite R-tree | 176 us | 242 us | 174 us | 6.90 |  | 1.00 |
| parallel 100 m | original on LevelDB | 48.7 ms | 51.0 ms | 47.9 ms | 7.40 | 135,135 | 135,135 |
| parallel 100 m | LevelDB binary keys | 10.8 ms | 10.9 ms | 8.1 ms | 7.20 | 36,855 | 1.00 |
| meridian 100 m | GeoTrie | 5.1 us | 9.9 us | 3.5 us | 3.50 | 4,801 | 20 |
| meridian 100 m | GeoTrie frozen | 4.9 us | 10.0 us | 3.4 us | 3.50 | 4,801 | 20 |
| meridian 100 m | dense grid | 11.7 us | 18.2 us | 7.4 us | 3.50 | 144 | 1.00 |
| meridian 100 m | hash grid | 40.2 us | 73.8 us | 29.7 us | 3.50 | 71 | 1.00 |
| meridian 100 m | flat keys | 373 us | 375 us | 374 us | 3.50 | 288,184 | 1.00 |
| meridian 100 m | flat keys 4 cells untested | 54.3 us | 90.0 us | 54.5 us | 3.50 | 288,184 | 288,184 |
| meridian 100 m | packed R-tree | 5.8 us | 11.3 us | 2.6 us | 3.50 | 1,162 | 1.00 |
| meridian 100 m | full scan | 112 us | 119 us | 112 us | 3.50 | 288,184 | 1.00 |
| meridian 100 m | SQLite R-tree | 137 us | 181 us | 119 us | 3.50 |  | 1.00 |
| meridian 100 m | original on LevelDB | 45.4 ms | 46.1 ms | 45.7 ms | 3.60 | 277,778 | 277,778 |
| meridian 100 m | LevelDB binary keys | 7.6 ms | 7.8 ms | 7.5 ms | 3.90 | 64,798 | 1.00 |
| place 100,000 m | GeoTrie | 250 ns | 750 ns | 205 ns | 62 | 8.63 | 1.29 |
| place 100,000 m | GeoTrie frozen | 250 ns | 667 ns | 191 ns | 62 | 8.63 | 1.29 |
| place 100,000 m | dense grid | 625 ns | 1000 ns | 272 ns | 62 | 1.50 | 1.27 |
| place 100,000 m | hash grid | 8.8 us | 28.5 us | 7.6 us | 62 | 1.38 | 1.27 |
| place 100,000 m | flat keys | 1.0 us | 3.2 us | 764 ns | 62 | 13 | 1.27 |
| place 100,000 m | flat keys 4 cells untested | 958 ns | 3.1 us | 434 ns | 62 | 13 | 13 |
| place 100,000 m | packed R-tree | 416 ns | 958 ns | 329 ns | 62 | 2.80 | 1.27 |
| place 100,000 m | full scan | 113 us | 226 us | 116 us | 63 | 16,264 | 1.26 |
| place 100,000 m | SQLite R-tree | 13.9 us | 24.5 us | 12.2 us | 63 |  | 1.26 |
| place 100,000 m | original on LevelDB | 33.4 us | 223 us | 54.8 us | 63 | 19 | 19 |
| place 100,000 m | LevelDB binary keys | 9.2 us | 14.7 us | 8.8 us | 63 | 3.05 | 1.26 |
| polar 100,000 m | GeoTrie | 208 ns | 750 ns | 295 ns | 63 | 13 | 1.49 |
| polar 100,000 m | GeoTrie frozen | 167 ns | 708 ns | 277 ns | 63 | 13 | 1.49 |
| polar 100,000 m | dense grid | 166 ns | 583 ns | 155 ns | 63 | 1.64 | 1.46 |
| polar 100,000 m | hash grid | 76.6 us | 567 us | 143 us | 63 | 1.55 | 1.46 |
| polar 100,000 m | flat keys | 4.0 us | 374 us | 76.8 us | 63 | 3,237 | 1.46 |
| polar 100,000 m | flat keys 4 cells untested | 833 ns | 54.5 us | 11.2 us | 63 | 3,237 | 3,237 |
| polar 100,000 m | packed R-tree | 167 ns | 708 ns | 272 ns | 63 | 4.81 | 1.46 |
| polar 100,000 m | full scan | 113 us | 235 us | 124 us | 62 | 17,471 | 1.47 |
| polar 100,000 m | SQLite R-tree | 12.9 us | 58.7 us | 16.7 us | 62 |  | 1.47 |
| polar 100,000 m | original on LevelDB | 1.7 ms | 45.8 ms | 9.7 ms | 62 | 3,400 | 3,400 |
| polar 100,000 m | LevelDB binary keys | 16.0 us | 4.7 ms | 1.1 ms | 63 | 549 | 1.51 |
| place 1,000,000 m | GeoTrie | 3.5 us | 8.2 us | 2.3 us | 6,173 | 1.82 | 1.31 |
| place 1,000,000 m | GeoTrie frozen | 3.1 us | 7.2 us | 1.9 us | 6,173 | 1.82 | 1.31 |
| place 1,000,000 m | dense grid | 10.8 us | 14.8 us | 3.5 us | 6,173 | 1.33 | 1.31 |
| place 1,000,000 m | hash grid | 599 us | 5.8 ms | 735 us | 6,173 | 1.32 | 1.31 |
| place 1,000,000 m | flat keys | 18.8 us | 376 us | 28.3 us | 6,173 | 12 | 1.31 |
| place 1,000,000 m | flat keys 4 cells untested | 3.1 us | 65.1 us | 4.1 us | 6,173 | 12 | 12 |
| place 1,000,000 m | packed R-tree | 5.2 us | 11.6 us | 2.4 us | 6,173 | 1.44 | 1.31 |
| place 1,000,000 m | full scan | 217 us | 341 us | 223 us | 6,173 | 170 | 1.31 |
| place 1,000,000 m | SQLite R-tree | 740 us | 1.4 ms | 754 us | 6,173 |  | 1.31 |
| place 1,000,000 m | original on LevelDB | 8.2 ms | 46.9 ms | 8.6 ms | 6,190 | 30 | 30 |
| place 1,000,000 m | LevelDB binary keys | 476 us | 4.7 ms | 567 us | 6,173 | 2.95 | 1.31 |
| polar 1,000,000 m | GeoTrie | 2.6 us | 8.5 us | 2.3 us | 6,227 | 2.06 | 1.66 |
| polar 1,000,000 m | GeoTrie frozen | 2.2 us | 7.3 us | 2.2 us | 6,227 | 2.06 | 1.66 |
| polar 1,000,000 m | dense grid | 1.0 us | 5.8 us | 923 ns | 6,227 | 1.68 | 1.65 |
| polar 1,000,000 m | hash grid | 4.0 ms | 4.8 ms | 3.9 ms | 6,227 | 1.67 | 1.65 |
| polar 1,000,000 m | flat keys | 373 us | 378 us | 375 us | 6,227 | 161 | 1.65 |
| polar 1,000,000 m | flat keys 4 cells untested | 54.3 us | 85.3 us | 54.3 us | 6,227 | 161 | 161 |
| polar 1,000,000 m | packed R-tree | 3.3 us | 10.8 us | 3.1 us | 6,227 | 1.85 | 1.65 |
| polar 1,000,000 m | full scan | 222 us | 280 us | 213 us | 6,227 | 161 | 1.65 |
| polar 1,000,000 m | SQLite R-tree | 924 us | 1.2 ms | 883 us | 6,227 |  | 1.65 |
| polar 1,000,000 m | original on LevelDB | 45.6 ms | 45.9 ms | 46.6 ms | 6,235 | 160 | 160 |
| polar 1,000,000 m | LevelDB binary keys | 4.5 ms | 4.8 ms | 4.5 ms | 6,220 | 24 | 1.66 |

## tokyo-places, 115,088 places, 3 seed(s)

| | Bytes per place | Build |
|---|---:|---:|
| GeoTrie | 14.2 | 5 ms |
| GeoTrie frozen | 6.2 | 6 ms |
| dense grid | 20.0 | 5 ms |
| hash grid | 12.2 | 6 ms |
| flat keys | 12.0 | 5 ms |
| flat keys 4 cells untested | 12.0 | 5 ms |
| packed R-tree | 13.1 | 8 ms |
| full scan | 8.0 | 1 ms |
| SQLite R-tree | 59.0 | 338 ms |
| original on LevelDB | 21.0 | 102 ms |
| LevelDB binary keys | 19.4 | 86 ms |

| Area | Engine | p50 | p99 | Warm mean | Places wanted | Rows read per wanted | Returned per wanted |
|---|---|---:|---:|---:|---:|---:|---:|
| place 50 m | GeoTrie | 53 ns | 173 ns | 82 ns | 13 | 19 | 1.23 |
| place 50 m | GeoTrie frozen | 53 ns | 166 ns | 79 ns | 13 | 19 | 1.23 |
| place 50 m | dense grid | 179 ns | 1.1 us | 269 ns | 13 | 110 | 1.19 |
| place 50 m | hash grid | 137 ns | 694 ns | 188 ns | 13 | 54 | 1.19 |
| place 50 m | flat keys | 317 ns | 699 ns | 355 ns | 13 | 2.21 | 1.19 |
| place 50 m | flat keys 4 cells untested | 179 ns | 513 ns | 187 ns | 13 | 6.45 | 6.45 |
| place 50 m | packed R-tree | 105 ns | 286 ns | 130 ns | 13 | 4.36 | 1.19 |
| place 50 m | full scan | 13.2 us | 17.5 us | 14.4 us | 13 | 9,036 | 1.19 |
| place 50 m | SQLite R-tree | 4.2 us | 14.1 us | 4.4 us | 13 |  | 1.19 |
| place 50 m | original on LevelDB | 6.1 us | 63.0 us | 9.7 us | 13 | 14 | 14 |
| place 50 m | LevelDB binary keys | 3.3 us | 9.2 us | 3.3 us | 13 | 2.19 | 1.19 |
| place 200 m | GeoTrie | 137 ns | 502 ns | 166 ns | 116 | 4.33 | 1.22 |
| place 200 m | GeoTrie frozen | 125 ns | 436 ns | 160 ns | 116 | 4.33 | 1.22 |
| place 200 m | dense grid | 441 ns | 3.7 us | 642 ns | 116 | 16 | 1.21 |
| place 200 m | hash grid | 290 ns | 2.5 us | 424 ns | 116 | 8.75 | 1.21 |
| place 200 m | flat keys | 499 ns | 1.4 us | 530 ns | 116 | 2.26 | 1.21 |
| place 200 m | flat keys 4 cells untested | 235 ns | 1.0 us | 265 ns | 116 | 6.25 | 6.25 |
| place 200 m | packed R-tree | 206 ns | 677 ns | 229 ns | 116 | 1.96 | 1.21 |
| place 200 m | full scan | 13.8 us | 20.8 us | 14.5 us | 106 | 1,098 | 1.21 |
| place 200 m | SQLite R-tree | 12.7 us | 74.9 us | 16.3 us | 106 |  | 1.21 |
| place 200 m | original on LevelDB | 45.0 us | 413 us | 71.0 us | 106 | 14 | 14 |
| place 200 m | LevelDB binary keys | 7.8 us | 55.8 us | 10.7 us | 106 | 2.26 | 1.21 |
| place 500 m | GeoTrie | 305 ns | 1.1 us | 342 ns | 506 | 2.44 | 1.20 |
| place 500 m | GeoTrie frozen | 263 ns | 958 ns | 328 ns | 506 | 2.44 | 1.20 |
| place 500 m | dense grid | 679 ns | 5.4 us | 1.1 us | 506 | 5.88 | 1.20 |
| place 500 m | hash grid | 540 ns | 3.7 us | 790 ns | 506 | 3.76 | 1.20 |
| place 500 m | flat keys | 833 ns | 2.9 us | 956 ns | 506 | 1.99 | 1.20 |
| place 500 m | flat keys 4 cells untested | 346 ns | 1.4 us | 413 ns | 506 | 5.22 | 5.22 |
| place 500 m | packed R-tree | 373 ns | 1.3 us | 426 ns | 506 | 1.50 | 1.20 |
| place 500 m | full scan | 15.2 us | 25.7 us | 16.6 us | 503 | 229 | 1.20 |
| place 500 m | SQLite R-tree | 39.9 us | 351 us | 60.6 us | 503 |  | 1.20 |
| place 500 m | original on LevelDB | 82.3 us | 608 us | 125 us | 503 | 5.34 | 5.34 |
| place 500 m | LevelDB binary keys | 24.8 us | 193 us | 37.1 us | 503 | 2.01 | 1.20 |
| place 2,000 m | GeoTrie | 1.5 us | 3.3 us | 1.5 us | 4,524 | 1.59 | 1.21 |
| place 2,000 m | GeoTrie frozen | 1.3 us | 3.0 us | 1.4 us | 4,524 | 1.59 | 1.21 |
| place 2,000 m | dense grid | 2.5 us | 8.4 us | 3.0 us | 4,524 | 2.17 | 1.21 |
| place 2,000 m | hash grid | 2.1 us | 6.3 us | 2.4 us | 4,524 | 1.81 | 1.21 |
| place 2,000 m | flat keys | 3.9 us | 10.4 us | 4.5 us | 4,524 | 2.09 | 1.21 |
| place 2,000 m | flat keys 4 cells untested | 1.3 us | 3.4 us | 1.4 us | 4,524 | 5.38 | 5.38 |
| place 2,000 m | packed R-tree | 1.4 us | 3.4 us | 1.5 us | 4,524 | 1.31 | 1.21 |
| place 2,000 m | full scan | 29.7 us | 47.8 us | 29.4 us | 4,475 | 26 | 1.22 |
| place 2,000 m | SQLite R-tree | 425 us | 1.5 ms | 488 us | 4,497 |  | 1.22 |
| place 2,000 m | original on LevelDB | 1.1 ms | 2.6 ms | 1.1 ms | 4,856 | 5.18 | 5.18 |
| place 2,000 m | LevelDB binary keys | 282 us | 835 us | 314 us | 4,475 | 2.13 | 1.22 |
| place 10,000 m | GeoTrie | 7.6 us | 11.4 us | 6.9 us | 60,361 | 1.20 | 1.14 |
| place 10,000 m | GeoTrie frozen | 7.2 us | 10.9 us | 6.6 us | 60,361 | 1.20 | 1.14 |
| place 10,000 m | dense grid | 8.6 us | 12.6 us | 8.2 us | 60,361 | 1.25 | 1.14 |
| place 10,000 m | hash grid | 12.1 us | 17.4 us | 11.2 us | 60,361 | 1.21 | 1.14 |
| place 10,000 m | flat keys | 41.7 us | 47.6 us | 40.3 us | 60,361 | 1.61 | 1.14 |
| place 10,000 m | flat keys 4 cells untested | 5.6 us | 9.9 us | 5.7 us | 60,361 | 1.89 | 1.89 |
| place 10,000 m | packed R-tree | 7.7 us | 13.8 us | 7.0 us | 60,361 | 1.16 | 1.14 |
| place 10,000 m | full scan | 40.3 us | 75.7 us | 46.4 us | 60,361 | 1.91 | 1.14 |
| place 10,000 m | SQLite R-tree | 8.4 ms | 9.9 ms | 7.6 ms | 59,978 |  | 1.14 |
| place 10,000 m | original on LevelDB | 5.7 ms | 7.3 ms | 6.7 ms | 59,412 | 1.94 | 1.94 |
| place 10,000 m | LevelDB binary keys | 3.5 ms | 5.1 ms | 3.7 ms | 60,582 | 1.60 | 1.13 |
| anywhere 500 m | GeoTrie | 1 ns | 41 ns | 13 ns | 0.00 |  | 0.00 |
| anywhere 500 m | GeoTrie frozen | 1 ns | 12 ns | 13 ns | 0.00 |  | 0.00 |
| anywhere 500 m | dense grid | 1 ns | 42 ns | 7 ns | 0.00 | 222 | 0.00 |
| anywhere 500 m | hash grid | 1 ns | 42 ns | 30 ns | 0.00 |  | 0.00 |
| anywhere 500 m | flat keys | 125 ns | 208 ns | 145 ns | 0.00 |  | 0.00 |
| anywhere 500 m | flat keys 4 cells untested | 41 ns | 84 ns | 50 ns | 0.00 |  | 0.00 |
| anywhere 500 m | packed R-tree | 1 ns | 42 ns | 24 ns | 0.00 | 6,693 | 0.00 |
| anywhere 500 m | full scan | 13.3 us | 14.3 us | 13.5 us | 0.00 | 23,017,600 | 0.00 |
| anywhere 500 m | SQLite R-tree | 1.3 us | 2.1 us | 1.3 us | 0.00 |  | 0.00 |
| anywhere 500 m | original on LevelDB | 792 ns | 2.4 us | 855 ns | 0.00 |  | 0.00 |
| anywhere 500 m | LevelDB binary keys | 1.2 us | 2.7 us | 1.1 us | 0.00 |  | 0.00 |
| anywhere 5,000 m | GeoTrie | 1 ns | 42 ns | 17 ns | 9.57 | 556 | 1.16 |
| anywhere 5,000 m | GeoTrie frozen | 1 ns | 41 ns | 16 ns | 9.57 | 556 | 1.16 |
| anywhere 5,000 m | dense grid | 12 ns | 87 ns | 20 ns | 9.57 | 91 | 1.16 |
| anywhere 5,000 m | hash grid | 680 ns | 833 ns | 784 ns | 9.57 | 36 | 1.16 |
| anywhere 5,000 m | flat keys | 83 ns | 179 ns | 112 ns | 9.57 | 840 | 1.16 |
| anywhere 5,000 m | flat keys 4 cells untested | 41 ns | 96 ns | 58 ns | 9.57 | 30,167 | 30,167 |
| anywhere 5,000 m | packed R-tree | 1 ns | 42 ns | 27 ns | 9.57 | 2,311 | 1.16 |
| anywhere 5,000 m | full scan | 13.4 us | 18.0 us | 16.7 us | 5.03 | 15,347,611 | 0.44 |
| anywhere 5,000 m | SQLite R-tree | 1.7 us | 5.1 us | 2.3 us | 5.03 |  | 0.44 |
| anywhere 5,000 m | original on LevelDB | 936 ns | 6.6 us | 2.4 us | 5.03 | 713 | 476 |
| anywhere 5,000 m | LevelDB binary keys | 1.1 us | 2.7 us | 2.1 us | 5.03 | 634 | 0.44 |
| parallel 100 m | GeoTrie | 1.6 us | 4.3 us | 1.4 us | 691 | 5.78 | 1.02 |
| parallel 100 m | GeoTrie frozen | 1.2 us | 3.6 us | 1.1 us | 691 | 5.78 | 1.02 |
| parallel 100 m | dense grid | 4.6 us | 11.0 us | 4.3 us | 691 | 17 | 1.00 |
| parallel 100 m | hash grid | 5.6 us | 13.9 us | 5.0 us | 691 | 13 | 1.00 |
| parallel 100 m | flat keys | 44.2 us | 59.4 us | 45.1 us | 691 | 167 | 1.00 |
| parallel 100 m | flat keys 4 cells untested | 6.3 us | 11.3 us | 6.4 us | 691 | 167 | 167 |
| parallel 100 m | packed R-tree | 1.7 us | 6.1 us | 1.5 us | 691 | 2.65 | 1.00 |
| parallel 100 m | full scan | 19.6 us | 29.5 us | 22.3 us | 691 | 167 | 1.00 |
| parallel 100 m | SQLite R-tree | 99.7 us | 259 us | 105 us | 691 |  | 1.00 |
| parallel 100 m | original on LevelDB | 5.8 ms | 6.1 ms | 5.8 ms | 583 | 207 | 207 |
| parallel 100 m | LevelDB binary keys | 4.2 ms | 4.7 ms | 4.2 ms | 630 | 183 | 1.00 |
| meridian 100 m | GeoTrie | 2.3 us | 5.2 us | 2.1 us | 494 | 14 | 1.05 |
| meridian 100 m | GeoTrie frozen | 2.0 us | 4.9 us | 1.8 us | 494 | 14 | 1.05 |
| meridian 100 m | dense grid | 4.4 us | 10.7 us | 3.7 us | 494 | 19 | 1.00 |
| meridian 100 m | hash grid | 4.8 us | 10.5 us | 4.2 us | 494 | 13 | 1.00 |
| meridian 100 m | flat keys | 44.0 us | 46.0 us | 48.6 us | 494 | 233 | 1.00 |
| meridian 100 m | flat keys 4 cells untested | 6.1 us | 11.2 us | 6.2 us | 494 | 233 | 233 |
| meridian 100 m | packed R-tree | 2.1 us | 6.4 us | 1.9 us | 494 | 4.06 | 1.00 |
| meridian 100 m | full scan | 17.4 us | 21.8 us | 20.4 us | 494 | 233 | 1.00 |
| meridian 100 m | SQLite R-tree | 106 us | 239 us | 103 us | 494 |  | 1.00 |
| meridian 100 m | original on LevelDB | 5.3 ms | 6.6 ms | 5.7 ms | 425 | 274 | 274 |
| meridian 100 m | LevelDB binary keys | 4.0 ms | 5.1 ms | 5.2 ms | 427 | 270 | 1.00 |

## tokyo-streets, 1,016,439 places, 3 seed(s)

| | Bytes per place | Build |
|---|---:|---:|
| GeoTrie | 14.1 | 39 ms |
| GeoTrie frozen | 6.1 | 43 ms |
| dense grid | 12.7 | 54 ms |
| hash grid | 12.1 | 52 ms |
| flat keys | 12.0 | 41 ms |
| flat keys 4 cells untested | 12.0 | 51 ms |
| packed R-tree | 13.1 | 73 ms |
| full scan | 8.0 | 4 ms |
| SQLite R-tree | 60.0 | 3,718 ms |
| original on LevelDB | 21.3 | 595 ms |
| LevelDB binary keys | 19.1 | 513 ms |

| Area | Engine | p50 | p99 | Warm mean | Places wanted | Rows read per wanted | Returned per wanted |
|---|---|---:|---:|---:|---:|---:|---:|
| place 50 m | GeoTrie | 187 ns | 584 ns | 141 ns | 31 | 11 | 1.20 |
| place 50 m | GeoTrie frozen | 176 ns | 529 ns | 135 ns | 31 | 11 | 1.20 |
| place 50 m | dense grid | 258 ns | 722 ns | 124 ns | 31 | 4.96 | 1.19 |
| place 50 m | hash grid | 353 ns | 1.2 us | 284 ns | 31 | 23 | 1.19 |
| place 50 m | flat keys | 771 ns | 1.8 us | 559 ns | 31 | 2.19 | 1.19 |
| place 50 m | flat keys 4 cells untested | 567 ns | 1.6 us | 339 ns | 31 | 7.12 | 7.12 |
| place 50 m | packed R-tree | 296 ns | 749 ns | 200 ns | 31 | 2.93 | 1.19 |
| place 50 m | full scan | 119 us | 170 us | 135 us | 33 | 31,538 | 1.18 |
| place 50 m | SQLite R-tree | 8.3 us | 34.3 us | 8.8 us | 33 |  | 1.18 |
| place 50 m | original on LevelDB | 20.4 us | 140 us | 33.2 us | 33 | 17 | 17 |
| place 50 m | LevelDB binary keys | 5.8 us | 18.1 us | 5.6 us | 33 | 2.20 | 1.18 |
| place 200 m | GeoTrie | 483 ns | 1.4 us | 437 ns | 305 | 3.41 | 1.25 |
| place 200 m | GeoTrie frozen | 454 ns | 1.3 us | 390 ns | 305 | 3.41 | 1.25 |
| place 200 m | dense grid | 795 ns | 2.1 us | 598 ns | 305 | 2.09 | 1.24 |
| place 200 m | hash grid | 921 ns | 2.5 us | 863 ns | 305 | 5.01 | 1.24 |
| place 200 m | flat keys | 1.6 us | 4.4 us | 1.3 us | 305 | 2.55 | 1.24 |
| place 200 m | flat keys 4 cells untested | 952 ns | 4.2 us | 606 ns | 305 | 8.91 | 8.91 |
| place 200 m | packed R-tree | 769 ns | 1.9 us | 643 ns | 305 | 1.73 | 1.24 |
| place 200 m | full scan | 118 us | 129 us | 136 us | 293 | 3,471 | 1.24 |
| place 200 m | SQLite R-tree | 37.6 us | 231 us | 43.1 us | 293 |  | 1.24 |
| place 200 m | original on LevelDB | 255 us | 976 us | 336 us | 293 | 23 | 23 |
| place 200 m | LevelDB binary keys | 26.6 us | 116 us | 31.5 us | 293 | 2.58 | 1.24 |
| place 500 m | GeoTrie | 1.3 us | 2.7 us | 1.2 us | 1,607 | 2.07 | 1.25 |
| place 500 m | GeoTrie frozen | 1.2 us | 2.6 us | 1.1 us | 1,607 | 2.07 | 1.25 |
| place 500 m | dense grid | 2.1 us | 4.4 us | 1.6 us | 1,607 | 1.58 | 1.25 |
| place 500 m | hash grid | 2.2 us | 4.8 us | 2.3 us | 1,607 | 2.52 | 1.25 |
| place 500 m | flat keys | 3.4 us | 8.3 us | 2.8 us | 1,607 | 2.30 | 1.25 |
| place 500 m | flat keys 4 cells untested | 1.2 us | 6.0 us | 1.1 us | 1,607 | 7.14 | 7.14 |
| place 500 m | packed R-tree | 1.9 us | 3.7 us | 1.6 us | 1,607 | 1.45 | 1.25 |
| place 500 m | full scan | 122 us | 135 us | 127 us | 1,682 | 606 | 1.24 |
| place 500 m | SQLite R-tree | 187 us | 890 us | 324 us | 1,682 |  | 1.24 |
| place 500 m | original on LevelDB | 558 us | 2.9 ms | 779 us | 1,694 | 7.16 | 7.16 |
| place 500 m | LevelDB binary keys | 123 us | 620 us | 219 us | 1,708 | 2.25 | 1.24 |
| place 2,000 m | GeoTrie | 6.1 us | 9.9 us | 5.6 us | 20,819 | 1.46 | 1.25 |
| place 2,000 m | GeoTrie frozen | 6.0 us | 9.7 us | 5.6 us | 20,819 | 1.46 | 1.25 |
| place 2,000 m | dense grid | 8.7 us | 17.2 us | 7.4 us | 20,819 | 1.33 | 1.25 |
| place 2,000 m | hash grid | 10.3 us | 17.1 us | 10.7 us | 20,819 | 1.53 | 1.25 |
| place 2,000 m | flat keys | 21.4 us | 38.9 us | 24.2 us | 20,819 | 2.35 | 1.25 |
| place 2,000 m | flat keys 4 cells untested | 8.1 us | 19.3 us | 8.8 us | 20,819 | 6.90 | 6.90 |
| place 2,000 m | packed R-tree | 8.1 us | 13.5 us | 7.0 us | 20,819 | 1.30 | 1.25 |
| place 2,000 m | full scan | 142 us | 206 us | 182 us | 20,481 | 50 | 1.25 |
| place 2,000 m | SQLite R-tree | 2.4 ms | 4.1 ms | 2.7 ms | 19,947 |  | 1.26 |
| place 2,000 m | original on LevelDB | 6.0 ms | 15.0 ms | 7.3 ms | 20,086 | 7.48 | 7.48 |
| place 2,000 m | LevelDB binary keys | 1.7 ms | 3.1 ms | 1.7 ms | 20,603 | 2.32 | 1.26 |
| place 10,000 m | GeoTrie | 41.8 us | 74.6 us | 40.0 us | 372,098 | 1.22 | 1.19 |
| place 10,000 m | GeoTrie frozen | 40.6 us | 68.0 us | 38.7 us | 372,098 | 1.22 | 1.19 |
| place 10,000 m | dense grid | 52.1 us | 96.2 us | 45.2 us | 372,098 | 1.20 | 1.19 |
| place 10,000 m | hash grid | 84.4 us | 138 us | 79.5 us | 372,098 | 1.22 | 1.19 |
| place 10,000 m | flat keys | 345 us | 381 us | 297 us | 372,098 | 2.02 | 1.19 |
| place 10,000 m | flat keys 4 cells untested | 57.1 us | 84.9 us | 64.6 us | 372,098 | 2.67 | 2.67 |
| place 10,000 m | packed R-tree | 45.3 us | 79.7 us | 43.5 us | 372,098 | 1.19 | 1.19 |
| place 10,000 m | full scan | 311 us | 451 us | 317 us | 372,098 | 2.73 | 1.19 |
| place 10,000 m | SQLite R-tree | 50.6 ms | 63.4 ms | 45.3 ms | 405,334 |  | 1.18 |
| place 10,000 m | original on LevelDB | 47.1 ms | 49.7 ms | 51.0 ms | 405,334 | 2.52 | 2.52 |
| place 10,000 m | LevelDB binary keys | 31.7 ms | 35.2 ms | 30.6 ms | 405,334 | 2.04 | 1.18 |
| anywhere 500 m | GeoTrie | 759 ns | 2.3 us | 651 ns | 766 | 2.33 | 1.28 |
| anywhere 500 m | GeoTrie frozen | 705 ns | 2.3 us | 648 ns | 766 | 2.33 | 1.28 |
| anywhere 500 m | dense grid | 1.2 us | 3.7 us | 1.2 us | 766 | 1.65 | 1.27 |
| anywhere 500 m | hash grid | 1.3 us | 3.9 us | 1.2 us | 766 | 2.74 | 1.27 |
| anywhere 500 m | flat keys | 2.0 us | 6.9 us | 1.8 us | 766 | 2.47 | 1.27 |
| anywhere 500 m | flat keys 4 cells untested | 804 ns | 4.3 us | 796 ns | 766 | 8.42 | 8.42 |
| anywhere 500 m | packed R-tree | 1.1 us | 3.2 us | 891 ns | 766 | 1.53 | 1.27 |
| anywhere 500 m | full scan | 119 us | 175 us | 145 us | 755 | 1,350 | 1.27 |
| anywhere 500 m | SQLite R-tree | 95.1 us | 567 us | 126 us | 755 |  | 1.27 |
| anywhere 500 m | original on LevelDB | 268 us | 1.5 ms | 374 us | 751 | 8.54 | 8.54 |
| anywhere 500 m | LevelDB binary keys | 68.5 us | 305 us | 90.2 us | 755 | 2.45 | 1.27 |
| anywhere 5,000 m | GeoTrie | 11.8 us | 30.6 us | 14.5 us | 75,522 | 1.34 | 1.26 |
| anywhere 5,000 m | GeoTrie frozen | 11.9 us | 30.8 us | 12.2 us | 75,522 | 1.34 | 1.26 |
| anywhere 5,000 m | dense grid | 16.7 us | 44.4 us | 18.1 us | 75,522 | 1.29 | 1.26 |
| anywhere 5,000 m | hash grid | 23.9 us | 52.6 us | 27.5 us | 75,522 | 1.37 | 1.26 |
| anywhere 5,000 m | flat keys | 77.7 us | 236 us | 93.5 us | 75,522 | 3.05 | 1.26 |
| anywhere 5,000 m | flat keys 4 cells untested | 33.0 us | 68.8 us | 42.6 us | 75,522 | 8.60 | 8.60 |
| anywhere 5,000 m | packed R-tree | 13.7 us | 37.1 us | 15.2 us | 75,522 | 1.28 | 1.26 |
| anywhere 5,000 m | full scan | 180 us | 296 us | 205 us | 78,914 | 13 | 1.26 |
| anywhere 5,000 m | SQLite R-tree | 9.7 ms | 19.2 ms | 10.6 ms | 75,444 |  | 1.26 |
| anywhere 5,000 m | original on LevelDB | 27.6 ms | 53.3 ms | 33.2 ms | 81,306 | 8.17 | 8.17 |
| anywhere 5,000 m | LevelDB binary keys | 9.5 ms | 19.8 ms | 8.6 ms | 74,117 | 3.31 | 1.25 |
| parallel 100 m | GeoTrie | 7.4 us | 14.1 us | 6.2 us | 4,628 | 3.15 | 1.01 |
| parallel 100 m | GeoTrie frozen | 6.7 us | 12.7 us | 5.5 us | 4,628 | 3.15 | 1.01 |
| parallel 100 m | dense grid | 2.8 us | 7.1 us | 3.1 us | 4,628 | 2.29 | 1.00 |
| parallel 100 m | hash grid | 33.0 us | 58.0 us | 30.8 us | 4,628 | 6.06 | 1.00 |
| parallel 100 m | flat keys | 380 us | 385 us | 383 us | 4,628 | 220 | 1.00 |
| parallel 100 m | flat keys 4 cells untested | 57.8 us | 89.5 us | 58.7 us | 4,628 | 220 | 220 |
| parallel 100 m | packed R-tree | 10.2 us | 20.5 us | 7.2 us | 4,628 | 1.71 | 1.00 |
| parallel 100 m | full scan | 134 us | 145 us | 132 us | 4,628 | 220 | 1.00 |
| parallel 100 m | SQLite R-tree | 586 us | 762 us | 528 us | 4,628 |  | 1.00 |
| parallel 100 m | original on LevelDB | 44.9 ms | 45.6 ms | 44.7 ms | 4,859 | 211 | 211 |
| parallel 100 m | LevelDB binary keys | 33.6 ms | 34.5 ms | 33.2 ms | 4,859 | 211 | 1.00 |
| meridian 100 m | GeoTrie | 10.9 us | 21.5 us | 9.8 us | 3,055 | 6.99 | 1.02 |
| meridian 100 m | GeoTrie frozen | 9.8 us | 19.8 us | 8.7 us | 3,055 | 6.99 | 1.02 |
| meridian 100 m | dense grid | 13.5 us | 39.7 us | 8.5 us | 3,055 | 2.63 | 1.00 |
| meridian 100 m | hash grid | 31.2 us | 57.4 us | 26.5 us | 3,055 | 6.28 | 1.00 |
| meridian 100 m | flat keys | 381 us | 385 us | 382 us | 3,055 | 333 | 1.00 |
| meridian 100 m | flat keys 4 cells untested | 55.3 us | 86.2 us | 55.5 us | 3,055 | 333 | 333 |
| meridian 100 m | packed R-tree | 10.8 us | 23.0 us | 7.1 us | 3,055 | 2.41 | 1.00 |
| meridian 100 m | full scan | 128 us | 135 us | 127 us | 3,055 | 333 | 1.00 |
| meridian 100 m | SQLite R-tree | 457 us | 650 us | 427 us | 3,055 |  | 1.00 |
| meridian 100 m | original on LevelDB | 44.7 ms | 45.6 ms | 44.5 ms | 2,955 | 346 | 346 |
| meridian 100 m | LevelDB binary keys | 33.3 ms | 34.1 ms | 33.3 ms | 2,955 | 346 | 1.00 |

## world, 1,000,000 places, 3 seed(s)

| | Bytes per place | Build |
|---|---:|---:|
| GeoTrie | 14.2 | 61 ms |
| GeoTrie frozen | 6.2 | 64 ms |
| dense grid | 20.0 | 66 ms |
| hash grid | 20.9 | 85 ms |
| flat keys | 12.0 | 57 ms |
| flat keys 4 cells untested | 12.0 | 57 ms |
| packed R-tree | 13.1 | 91 ms |
| full scan | 8.0 | 4 ms |
| SQLite R-tree | 57.9 | 3,370 ms |
| original on LevelDB | 24.6 | 1,008 ms |
| LevelDB binary keys | 20.8 | 820 ms |

| Area | Engine | p50 | p99 | Warm mean | Places wanted | Rows read per wanted | Returned per wanted |
|---|---|---:|---:|---:|---:|---:|---:|
| place 50 m | GeoTrie | 95 ns | 230 ns | 81 ns | 1.00 | 166 | 1.52 |
| place 50 m | GeoTrie frozen | 83 ns | 230 ns | 82 ns | 1.00 | 166 | 1.52 |
| place 50 m | dense grid | 120 ns | 2.1 us | 211 ns | 1.00 | 1,319 | 1.01 |
| place 50 m | hash grid | 76 ns | 518 ns | 70 ns | 1.00 | 194 | 1.01 |
| place 50 m | flat keys | 163 ns | 371 ns | 143 ns | 1.00 | 1.42 | 1.01 |
| place 50 m | flat keys 4 cells untested | 148 ns | 344 ns | 133 ns | 1.00 | 1.67 | 1.67 |
| place 50 m | packed R-tree | 121 ns | 293 ns | 113 ns | 1.00 | 28 | 1.01 |
| place 50 m | full scan | 114 us | 119 us | 115 us | 1.10 | 940,499 | 1.01 |
| place 50 m | SQLite R-tree | 4.9 us | 14.2 us | 3.8 us | 1.10 |  | 1.01 |
| place 50 m | original on LevelDB | 1.8 us | 5.2 us | 1.4 us | 1.10 | 2.61 | 2.61 |
| place 50 m | LevelDB binary keys | 3.2 us | 5.8 us | 2.5 us | 1.10 | 1.10 | 1.01 |
| place 200 m | GeoTrie | 96 ns | 273 ns | 86 ns | 1.67 | 112 | 1.55 |
| place 200 m | GeoTrie frozen | 95 ns | 273 ns | 84 ns | 1.67 | 112 | 1.55 |
| place 200 m | dense grid | 120 ns | 2.3 us | 241 ns | 1.67 | 929 | 1.12 |
| place 200 m | hash grid | 87 ns | 749 ns | 91 ns | 1.67 | 145 | 1.12 |
| place 200 m | flat keys | 216 ns | 556 ns | 190 ns | 1.67 | 4.56 | 1.12 |
| place 200 m | flat keys 4 cells untested | 216 ns | 528 ns | 178 ns | 1.67 | 6.56 | 6.56 |
| place 200 m | packed R-tree | 151 ns | 339 ns | 124 ns | 1.67 | 20 | 1.12 |
| place 200 m | full scan | 115 us | 122 us | 116 us | 1.70 | 593,597 | 1.09 |
| place 200 m | SQLite R-tree | 5.3 us | 14.3 us | 4.2 us | 1.70 |  | 1.09 |
| place 200 m | original on LevelDB | 2.3 us | 18.9 us | 2.5 us | 1.70 | 15 | 15 |
| place 200 m | LevelDB binary keys | 3.1 us | 6.8 us | 2.5 us | 1.70 | 2.44 | 1.09 |
| place 500 m | GeoTrie | 109 ns | 374 ns | 95 ns | 5.20 | 42 | 1.47 |
| place 500 m | GeoTrie frozen | 109 ns | 374 ns | 95 ns | 5.20 | 42 | 1.47 |
| place 500 m | dense grid | 154 ns | 2.9 us | 319 ns | 5.20 | 316 | 1.22 |
| place 500 m | hash grid | 143 ns | 1.3 us | 135 ns | 5.20 | 55 | 1.22 |
| place 500 m | flat keys | 317 ns | 870 ns | 251 ns | 5.20 | 5.92 | 1.22 |
| place 500 m | flat keys 4 cells untested | 273 ns | 742 ns | 211 ns | 5.20 | 8.66 | 8.66 |
| place 500 m | packed R-tree | 176 ns | 440 ns | 148 ns | 5.20 | 9.05 | 1.22 |
| place 500 m | full scan | 117 us | 154 us | 117 us | 5.53 | 183,188 | 1.23 |
| place 500 m | SQLite R-tree | 5.8 us | 21.0 us | 4.9 us | 5.53 |  | 1.23 |
| place 500 m | original on LevelDB | 3.2 us | 30.0 us | 4.0 us | 5.53 | 8.59 | 8.59 |
| place 500 m | LevelDB binary keys | 3.8 us | 9.3 us | 3.4 us | 5.53 | 2.50 | 1.23 |
| place 2,000 m | GeoTrie | 193 ns | 886 ns | 167 ns | 60 | 6.50 | 1.32 |
| place 2,000 m | GeoTrie frozen | 176 ns | 812 ns | 160 ns | 60 | 6.50 | 1.32 |
| place 2,000 m | dense grid | 273 ns | 8.8 us | 830 ns | 60 | 32 | 1.27 |
| place 2,000 m | hash grid | 296 ns | 9.0 us | 451 ns | 60 | 7.95 | 1.27 |
| place 2,000 m | flat keys | 506 ns | 3.2 us | 676 ns | 60 | 15 | 1.27 |
| place 2,000 m | flat keys 4 cells untested | 484 ns | 1.9 us | 383 ns | 60 | 21 | 21 |
| place 2,000 m | packed R-tree | 303 ns | 1.3 us | 247 ns | 60 | 2.64 | 1.27 |
| place 2,000 m | full scan | 116 us | 134 us | 123 us | 59 | 16,983 | 1.27 |
| place 2,000 m | SQLite R-tree | 8.5 us | 105 us | 12.4 us | 59 |  | 1.27 |
| place 2,000 m | original on LevelDB | 7.1 us | 603 us | 35.4 us | 59 | 13 | 13 |
| place 2,000 m | LevelDB binary keys | 5.1 us | 71.8 us | 8.2 us | 59 | 2.62 | 1.27 |
| place 10,000 m | GeoTrie | 389 ns | 4.4 us | 692 ns | 1,439 | 1.76 | 1.24 |
| place 10,000 m | GeoTrie frozen | 373 ns | 3.9 us | 633 ns | 1,439 | 1.76 | 1.24 |
| place 10,000 m | dense grid | 541 ns | 17.7 us | 1.9 us | 1,439 | 3.52 | 1.24 |
| place 10,000 m | hash grid | 1.4 us | 27.3 us | 2.5 us | 1,439 | 1.92 | 1.24 |
| place 10,000 m | flat keys | 1.1 us | 27.8 us | 3.9 us | 1,439 | 6.50 | 1.24 |
| place 10,000 m | flat keys 4 cells untested | 845 ns | 5.4 us | 1.0 us | 1,439 | 8.44 | 8.44 |
| place 10,000 m | packed R-tree | 595 ns | 5.6 us | 824 ns | 1,439 | 1.40 | 1.24 |
| place 10,000 m | full scan | 123 us | 368 us | 143 us | 1,489 | 688 | 1.24 |
| place 10,000 m | SQLite R-tree | 38.1 us | 1.9 ms | 174 us | 1,489 |  | 1.24 |
| place 10,000 m | original on LevelDB | 59.1 us | 9.2 ms | 909 us | 1,584 | 13 | 13 |
| place 10,000 m | LevelDB binary keys | 22.6 us | 1.3 ms | 138 us | 1,489 | 2.74 | 1.24 |
| anywhere 500 m | GeoTrie | 41 ns | 106 ns | 54 ns | 0.00 | 81,465 | 5.92 |
| anywhere 500 m | GeoTrie frozen | 41 ns | 130 ns | 55 ns | 0.00 | 81,465 | 5.92 |
| anywhere 500 m | dense grid | 1 ns | 52 ns | 6 ns | 0.00 | 255 | 1.08 |
| anywhere 500 m | hash grid | 1 ns | 60 ns | 18 ns | 0.00 | 43 | 1.08 |
| anywhere 500 m | flat keys | 109 ns | 187 ns | 102 ns | 0.00 | 12 | 1.08 |
| anywhere 500 m | flat keys 4 cells untested | 83 ns | 163 ns | 75 ns | 0.00 | 16 | 16 |
| anywhere 500 m | packed R-tree | 42 ns | 130 ns | 61 ns | 0.00 | 10,076 | 1.08 |
| anywhere 500 m | full scan | 115 us | 152 us | 119 us | 0.00 | 200,000,000 | 0.00 |
| anywhere 500 m | SQLite R-tree | 3.9 us | 9.6 us | 3.3 us | 0.00 |  | 0.00 |
| anywhere 500 m | original on LevelDB | 2.1 us | 4.7 us | 1.7 us | 0.00 | 2.00 | 0.67 |
| anywhere 500 m | LevelDB binary keys | 3.3 us | 6.6 us | 2.8 us | 0.00 | 1.00 | 0.00 |
| anywhere 5,000 m | GeoTrie | 41 ns | 148 ns | 58 ns | 0.10 | 1,910 | 1.54 |
| anywhere 5,000 m | GeoTrie frozen | 41 ns | 157 ns | 58 ns | 0.10 | 1,910 | 1.54 |
| anywhere 5,000 m | dense grid | 1 ns | 60 ns | 8 ns | 0.10 | 8.66 | 1.23 |
| anywhere 5,000 m | hash grid | 66 ns | 346 ns | 87 ns | 0.10 | 2.68 | 1.23 |
| anywhere 5,000 m | flat keys | 83 ns | 248 ns | 97 ns | 0.10 | 9.90 | 1.23 |
| anywhere 5,000 m | flat keys 4 cells untested | 83 ns | 259 ns | 88 ns | 0.10 | 14 | 14 |
| anywhere 5,000 m | packed R-tree | 42 ns | 143 ns | 60 ns | 0.10 | 238 | 1.23 |
| anywhere 5,000 m | full scan | 115 us | 120 us | 115 us | 0.03 | 38,888,889 | 1.08 |
| anywhere 5,000 m | SQLite R-tree | 3.9 us | 8.2 us | 3.0 us | 0.03 |  | 1.08 |
| anywhere 5,000 m | original on LevelDB | 1.8 us | 6.4 us | 1.4 us | 0.03 | 56 | 56 |
| anywhere 5,000 m | LevelDB binary keys | 2.5 us | 5.2 us | 2.1 us | 0.03 | 5.17 | 1.08 |
| parallel 100 m | GeoTrie | 4.0 us | 10.6 us | 2.8 us | 39 | 198 | 1.82 |
| parallel 100 m | GeoTrie frozen | 3.5 us | 10.0 us | 2.3 us | 39 | 198 | 1.82 |
| parallel 100 m | dense grid | 1.1 us | 15.7 us | 1.3 us | 39 | 179 | 1.00 |
| parallel 100 m | hash grid | 53.7 us | 114 us | 52.9 us | 39 | 63 | 1.00 |
| parallel 100 m | flat keys | 240 us | 246 us | 243 us | 39 | 17,691 | 1.00 |
| parallel 100 m | flat keys 4 cells untested | 61.0 us | 90.2 us | 60.2 us | 39 | 25,963 | 25,963 |
| parallel 100 m | packed R-tree | 4.2 us | 12.0 us | 2.4 us | 39 | 72 | 1.00 |
| parallel 100 m | full scan | 116 us | 125 us | 117 us | 39 | 25,963 | 1.00 |
| parallel 100 m | SQLite R-tree | 114 us | 195 us | 104 us | 39 |  | 1.00 |
| parallel 100 m | original on LevelDB | 45.6 ms | 46.9 ms | 45.8 ms | 18 | 89,484 | 89,484 |
| parallel 100 m | LevelDB binary keys | 12.1 ms | 13.7 ms | 10.5 ms | 28 | 16,747 | 1.00 |
| meridian 100 m | GeoTrie | 4.5 us | 14.6 us | 3.5 us | 30 | 350 | 3.21 |
| meridian 100 m | GeoTrie frozen | 3.9 us | 12.6 us | 3.0 us | 30 | 350 | 3.21 |
| meridian 100 m | dense grid | 6.2 us | 22.9 us | 3.5 us | 30 | 176 | 1.00 |
| meridian 100 m | hash grid | 31.2 us | 67.0 us | 28.4 us | 30 | 62 | 1.00 |
| meridian 100 m | flat keys | 255 us | 261 us | 241 us | 30 | 22,594 | 1.00 |
| meridian 100 m | flat keys 4 cells untested | 55.5 us | 87.9 us | 56.3 us | 30 | 33,896 | 33,896 |
| meridian 100 m | packed R-tree | 3.9 us | 14.5 us | 2.3 us | 30 | 89 | 1.00 |
| meridian 100 m | full scan | 114 us | 124 us | 114 us | 30 | 33,896 | 1.00 |
| meridian 100 m | SQLite R-tree | 159 us | 296 us | 143 us | 30 |  | 1.00 |
| meridian 100 m | original on LevelDB | 45.2 ms | 45.7 ms | 44.9 ms | 31 | 90,368 | 90,368 |
| meridian 100 m | LevelDB binary keys | 8.2 ms | 11.6 ms | 8.4 ms | 24 | 15,698 | 1.00 |
| place 100,000 m | GeoTrie | 513 ns | 6.4 us | 1.3 us | 16,242 | 1.02 | 1.01 |
| place 100,000 m | GeoTrie frozen | 472 ns | 6.2 us | 1.2 us | 16,242 | 1.02 | 1.01 |
| place 100,000 m | dense grid | 611 ns | 5.7 us | 1.1 us | 16,242 | 1.01 | 1.01 |
| place 100,000 m | hash grid | 14.8 us | 135 us | 24.7 us | 16,242 | 1.01 | 1.01 |
| place 100,000 m | flat keys | 1.6 us | 38.4 us | 8.7 us | 16,242 | 1.36 | 1.01 |
| place 100,000 m | flat keys 4 cells untested | 1.1 us | 7.8 us | 1.6 us | 16,242 | 1.54 | 1.54 |
| place 100,000 m | packed R-tree | 611 ns | 6.4 us | 1.3 us | 16,242 | 1.01 | 1.01 |
| place 100,000 m | full scan | 134 us | 505 us | 205 us | 17,268 | 59 | 1.01 |
| place 100,000 m | SQLite R-tree | 128 us | 8.6 ms | 1.4 ms | 17,096 |  | 1.01 |
| place 100,000 m | original on LevelDB | 96.3 us | 9.3 ms | 887 us | 16,488 | 1.29 | 1.29 |
| place 100,000 m | LevelDB binary keys | 49.3 us | 3.1 ms | 551 us | 17,342 | 1.03 | 1.01 |
| polar 100,000 m | GeoTrie | 221 ns | 2.3 us | 470 ns | 860 | 2.04 | 1.08 |
| polar 100,000 m | GeoTrie frozen | 193 ns | 2.2 us | 452 ns | 860 | 2.04 | 1.08 |
| polar 100,000 m | dense grid | 151 ns | 1.6 us | 282 ns | 860 | 1.11 | 1.07 |
| polar 100,000 m | hash grid | 184 us | 1.4 ms | 360 us | 860 | 1.09 | 1.07 |
| polar 100,000 m | flat keys | 1.9 us | 236 us | 46.4 us | 860 | 154 | 1.07 |
| polar 100,000 m | flat keys 4 cells untested | 815 ns | 55.1 us | 11.5 us | 860 | 244 | 244 |
| polar 100,000 m | packed R-tree | 208 ns | 2.6 us | 504 ns | 860 | 1.35 | 1.07 |
| polar 100,000 m | full scan | 113 us | 252 us | 129 us | 715 | 1,662 | 1.09 |
| polar 100,000 m | SQLite R-tree | 8.0 us | 773 us | 69.8 us | 715 |  | 1.09 |
| polar 100,000 m | original on LevelDB | 1.7 ms | 44.6 ms | 8.7 ms | 152 | 1,397 | 1,397 |
| polar 100,000 m | LevelDB binary keys | 35.8 us | 4.1 ms | 608 us | 697 | 29 | 1.07 |
| place 1,000,000 m | GeoTrie | 3.4 us | 10.8 us | 2.7 us | 24,128 | 1.12 | 1.05 |
| place 1,000,000 m | GeoTrie frozen | 3.2 us | 10.2 us | 2.5 us | 24,128 | 1.12 | 1.05 |
| place 1,000,000 m | dense grid | 6.7 us | 16.7 us | 3.0 us | 24,128 | 1.05 | 1.05 |
| place 1,000,000 m | hash grid | 926 us | 1.7 ms | 1.0 ms | 24,128 | 1.05 | 1.05 |
| place 1,000,000 m | flat keys | 15.5 us | 165 us | 25.8 us | 24,128 | 2.90 | 1.05 |
| place 1,000,000 m | flat keys 4 cells untested | 4.4 us | 48.0 us | 5.0 us | 24,128 | 3.79 | 3.79 |
| place 1,000,000 m | packed R-tree | 3.8 us | 9.9 us | 2.6 us | 24,128 | 1.06 | 1.05 |
| place 1,000,000 m | full scan | 253 us | 633 us | 284 us | 24,128 | 45 | 1.05 |
| place 1,000,000 m | SQLite R-tree | 917 us | 8.9 ms | 2.2 ms | 24,128 |  | 1.05 |
| place 1,000,000 m | original on LevelDB | 7.9 ms | 19.8 ms | 7.8 ms | 29,926 | 6.11 | 6.11 |
| place 1,000,000 m | LevelDB binary keys | 579 us | 4.0 ms | 1.0 ms | 24,128 | 1.40 | 1.05 |
| polar 1,000,000 m | GeoTrie | 2.2 us | 7.7 us | 1.8 us | 8,092 | 1.46 | 1.25 |
| polar 1,000,000 m | GeoTrie frozen | 1.9 us | 7.1 us | 1.8 us | 8,092 | 1.46 | 1.25 |
| polar 1,000,000 m | dense grid | 1.5 us | 7.5 us | 1.5 us | 8,092 | 1.26 | 1.25 |
| polar 1,000,000 m | hash grid | 1.4 ms | 1.4 ms | 1.4 ms | 8,092 | 1.25 | 1.25 |
| polar 1,000,000 m | flat keys | 238 us | 243 us | 241 us | 8,092 | 82 | 1.25 |
| polar 1,000,000 m | flat keys 4 cells untested | 55.7 us | 86.6 us | 55.8 us | 8,092 | 124 | 124 |
| polar 1,000,000 m | packed R-tree | 2.6 us | 10.6 us | 2.1 us | 8,092 | 1.32 | 1.25 |
| polar 1,000,000 m | full scan | 198 us | 319 us | 202 us | 8,092 | 124 | 1.25 |
| polar 1,000,000 m | SQLite R-tree | 887 us | 1.6 ms | 880 us | 8,092 |  | 1.25 |
| polar 1,000,000 m | original on LevelDB | 45.0 ms | 45.7 ms | 46.3 ms | 9,260 | 110 | 110 |
| polar 1,000,000 m | LevelDB binary keys | 3.8 ms | 4.4 ms | 3.9 ms | 8,611 | 13 | 1.24 |
| date line 2,000 m | GeoTrie | 137 ns | 410 ns | 174 ns | 57 | 9.52 | 1.39 |
| date line 2,000 m | GeoTrie frozen | 125 ns | 420 ns | 173 ns | 57 | 9.52 | 1.39 |
| date line 2,000 m | dense grid | 163 ns | 2.3 us | 479 ns | 57 | 27 | 1.25 |
| date line 2,000 m | hash grid | 137 ns | 820 ns | 204 ns | 57 | 7.59 | 1.25 |
| date line 2,000 m | flat keys | 403 ns | 1.2 us | 454 ns | 57 | 5.38 | 1.25 |
| date line 2,000 m | flat keys 4 cells untested | 347 ns | 864 ns | 344 ns | 57 | 8.42 | 8.42 |
| date line 2,000 m | packed R-tree | 193 ns | 507 ns | 225 ns | 57 | 2.85 | 1.25 |
| date line 2,000 m | full scan | 231 us | 245 us | 234 us | 57 | 35,075 | 1.25 |
| date line 2,000 m | SQLite R-tree | 9.2 us | 34.3 us | 11.6 us | 57 |  | 1.25 |
| date line 2,000 m | original on LevelDB | 10.3 us | 95.6 us | 24.0 us | 57 | 8.33 | 8.33 |
| date line 2,000 m | LevelDB binary keys | 6.2 us | 27.3 us | 8.2 us | 57 | 2.40 | 1.25 |
| date line 20,000 m | GeoTrie | 486 ns | 1.4 us | 662 ns | 2,719 | 1.44 | 1.15 |
| date line 20,000 m | GeoTrie frozen | 444 ns | 1.2 us | 644 ns | 2,719 | 1.44 | 1.15 |
| date line 20,000 m | dense grid | 583 ns | 3.1 us | 1.2 us | 2,719 | 1.64 | 1.15 |
| date line 20,000 m | hash grid | 1.8 us | 3.9 us | 2.2 us | 2,719 | 1.35 | 1.15 |
| date line 20,000 m | flat keys | 1.3 us | 5.2 us | 2.9 us | 2,719 | 2.41 | 1.15 |
| date line 20,000 m | flat keys 4 cells untested | 609 ns | 1.3 us | 625 ns | 2,719 | 2.60 | 2.60 |
| date line 20,000 m | packed R-tree | 611 ns | 1.8 us | 862 ns | 2,719 | 1.25 | 1.15 |
| date line 20,000 m | full scan | 257 us | 334 us | 270 us | 2,867 | 703 | 1.15 |
| date line 20,000 m | SQLite R-tree | 174 us | 695 us | 288 us | 2,867 |  | 1.15 |
| date line 20,000 m | original on LevelDB | 295 us | 598 us | 282 us | 2,867 | 2.21 | 2.21 |
| date line 20,000 m | LevelDB binary keys | 139 us | 362 us | 167 us | 2,867 | 1.78 | 1.15 |

## world-10, 10,000,000 places, 1 seed(s)

| | Bytes per place | Build |
|---|---:|---:|
| GeoTrie | 14.2 | 706 ms |
| GeoTrie frozen | 6.2 | 757 ms |
| dense grid | 20.0 | 859 ms |
| hash grid | 19.1 | 1,130 ms |
| flat keys | 12.0 | 776 ms |
| flat keys 4 cells untested | 12.0 | 710 ms |
| packed R-tree | 13.1 | 1,090 ms |
| full scan | 8.0 | 39 ms |

| Area | Engine | p50 | p99 | Warm mean | Places wanted | Rows read per wanted | Returned per wanted |
|---|---|---:|---:|---:|---:|---:|---:|
| place 50 m | GeoTrie | 83 ns | 167 ns | 99 ns | 1.30 | 134 | 1.12 |
| place 50 m | GeoTrie frozen | 125 ns | 208 ns | 94 ns | 1.30 | 134 | 1.12 |
| place 50 m | dense grid | 83 ns | 2.4 us | 224 ns | 1.30 | 1,183 | 1.07 |
| place 50 m | hash grid | 42 ns | 667 ns | 71 ns | 1.30 | 186 | 1.07 |
| place 50 m | flat keys | 291 ns | 500 ns | 265 ns | 1.30 | 2.22 | 1.07 |
| place 50 m | flat keys 4 cells untested | 208 ns | 375 ns | 176 ns | 1.30 | 6.14 | 6.14 |
| place 50 m | packed R-tree | 125 ns | 250 ns | 135 ns | 1.30 | 19 | 1.07 |
| place 50 m | full scan | 1.1 ms | 1.1 ms | 1.1 ms | 1.30 | 7,542,373 | 1.04 |
| place 200 m | GeoTrie | 125 ns | 292 ns | 122 ns | 8.30 | 29 | 1.27 |
| place 200 m | GeoTrie frozen | 125 ns | 292 ns | 120 ns | 8.30 | 29 | 1.27 |
| place 200 m | dense grid | 125 ns | 4.3 us | 349 ns | 8.30 | 253 | 1.23 |
| place 200 m | hash grid | 83 ns | 1.6 us | 136 ns | 8.30 | 44 | 1.23 |
| place 200 m | flat keys | 375 ns | 875 ns | 378 ns | 8.30 | 3.52 | 1.23 |
| place 200 m | flat keys 4 cells untested | 250 ns | 708 ns | 224 ns | 8.30 | 12 | 12 |
| place 200 m | packed R-tree | 166 ns | 375 ns | 156 ns | 8.30 | 5.80 | 1.23 |
| place 200 m | full scan | 1.1 ms | 1.1 ms | 1.1 ms | 7.60 | 1,313,433 | 1.25 |
| place 500 m | GeoTrie | 125 ns | 667 ns | 146 ns | 50 | 8.06 | 1.28 |
| place 500 m | GeoTrie frozen | 166 ns | 750 ns | 144 ns | 50 | 8.06 | 1.28 |
| place 500 m | dense grid | 292 ns | 11.9 us | 848 ns | 50 | 71 | 1.27 |
| place 500 m | hash grid | 208 ns | 2.4 us | 253 ns | 50 | 13 | 1.27 |
| place 500 m | flat keys | 541 ns | 1.6 us | 523 ns | 50 | 2.75 | 1.27 |
| place 500 m | flat keys 4 cells untested | 333 ns | 1.3 us | 294 ns | 50 | 8.99 | 8.99 |
| place 500 m | packed R-tree | 209 ns | 958 ns | 220 ns | 50 | 2.63 | 1.27 |
| place 500 m | full scan | 1.1 ms | 1.1 ms | 1.1 ms | 52 | 191,192 | 1.28 |
| place 2,000 m | GeoTrie | 791 ns | 4.6 us | 515 ns | 734 | 2.26 | 1.27 |
| place 2,000 m | GeoTrie frozen | 750 ns | 4.7 us | 508 ns | 734 | 2.26 | 1.27 |
| place 2,000 m | dense grid | 958 ns | 22.3 us | 2.1 us | 734 | 7.64 | 1.27 |
| place 2,000 m | hash grid | 1.3 us | 40.2 us | 1.5 us | 734 | 3.11 | 1.27 |
| place 2,000 m | flat keys | 1.8 us | 14.6 us | 1.7 us | 734 | 2.53 | 1.27 |
| place 2,000 m | flat keys 4 cells untested | 1.5 us | 6.7 us | 932 ns | 734 | 8.52 | 8.52 |
| place 2,000 m | packed R-tree | 958 ns | 6.2 us | 714 ns | 734 | 1.55 | 1.27 |
| place 2,000 m | full scan | 1.1 ms | 1.3 ms | 1.2 ms | 701 | 14,272 | 1.27 |
| place 10,000 m | GeoTrie | 1.6 us | 30.5 us | 3.5 us | 12,964 | 1.42 | 1.25 |
| place 10,000 m | GeoTrie frozen | 1.7 us | 29.4 us | 3.5 us | 12,964 | 1.42 | 1.25 |
| place 10,000 m | dense grid | 2.2 us | 70.2 us | 6.7 us | 12,964 | 1.97 | 1.25 |
| place 10,000 m | hash grid | 8.5 us | 757 us | 21.2 us | 12,964 | 1.51 | 1.25 |
| place 10,000 m | flat keys | 4.4 us | 188 us | 17.6 us | 12,964 | 3.31 | 1.25 |
| place 10,000 m | flat keys 4 cells untested | 2.8 us | 54.1 us | 8.6 us | 12,964 | 9.35 | 9.35 |
| place 10,000 m | packed R-tree | 2.3 us | 40.0 us | 4.6 us | 12,964 | 1.30 | 1.25 |
| place 10,000 m | full scan | 1.2 ms | 3.5 ms | 1.4 ms | 13,644 | 743 | 1.24 |
| anywhere 500 m | GeoTrie | 83 ns | 125 ns | 83 ns | 0.00 | 7,988 | 1.33 |
| anywhere 500 m | GeoTrie frozen | 83 ns | 125 ns | 76 ns | 0.00 | 7,988 | 1.33 |
| anywhere 500 m | dense grid | 1 ns | 42 ns | 7 ns | 0.00 | 49 | 1.00 |
| anywhere 500 m | hash grid | 1 ns | 42 ns | 29 ns | 0.00 | 8.83 | 1.00 |
| anywhere 500 m | flat keys | 291 ns | 459 ns | 250 ns | 0.00 | 2.00 | 1.00 |
| anywhere 500 m | flat keys 4 cells untested | 125 ns | 250 ns | 114 ns | 0.00 | 4.83 | 4.83 |
| anywhere 500 m | packed R-tree | 83 ns | 125 ns | 71 ns | 0.00 | 920 | 1.00 |
| anywhere 500 m | full scan | 1.1 ms | 1.2 ms | 1.1 ms | 0.00 | 860,000,000 | 0.00 |
| anywhere 5,000 m | GeoTrie | 83 ns | 208 ns | 89 ns | 3.50 | 53 | 1.28 |
| anywhere 5,000 m | GeoTrie frozen | 83 ns | 209 ns | 92 ns | 3.50 | 53 | 1.28 |
| anywhere 5,000 m | dense grid | 1 ns | 83 ns | 17 ns | 3.50 | 4.79 | 1.25 |
| anywhere 5,000 m | hash grid | 291 ns | 2.3 us | 366 ns | 3.50 | 1.82 | 1.25 |
| anywhere 5,000 m | flat keys | 250 ns | 500 ns | 237 ns | 3.50 | 2.58 | 1.25 |
| anywhere 5,000 m | flat keys 4 cells untested | 208 ns | 458 ns | 185 ns | 3.50 | 16 | 16 |
| anywhere 5,000 m | packed R-tree | 83 ns | 208 ns | 94 ns | 3.50 | 7.85 | 1.25 |
| anywhere 5,000 m | full scan | 1.1 ms | 1.1 ms | 1.1 ms | 10 | 958,019 | 1.25 |
| parallel 100 m | GeoTrie | 15.7 us | 32.7 us | 10.4 us | 305 | 78 | 1.30 |
| parallel 100 m | GeoTrie frozen | 15.5 us | 31.3 us | 10.0 us | 305 | 78 | 1.30 |
| parallel 100 m | dense grid | 2.3 us | 51.1 us | 6.1 us | 305 | 63 | 1.00 |
| parallel 100 m | hash grid | 205 us | 439 us | 191 us | 305 | 25 | 1.00 |
| parallel 100 m | flat keys | 1.4 ms | 1.6 ms | 1.3 ms | 305 | 11,104 | 1.00 |
| parallel 100 m | flat keys 4 cells untested | 894 us | 956 us | 880 us | 305 | 32,777 | 32,777 |
| parallel 100 m | packed R-tree | 17.5 us | 40.1 us | 9.9 us | 305 | 29 | 1.00 |
| parallel 100 m | full scan | 1.1 ms | 1.2 ms | 1.1 ms | 330 | 30,284 | 1.00 |
| meridian 100 m | GeoTrie | 18.3 us | 39.3 us | 12.5 us | 227 | 120 | 1.49 |
| meridian 100 m | GeoTrie frozen | 18.2 us | 37.6 us | 12.5 us | 227 | 120 | 1.49 |
| meridian 100 m | dense grid | 27.5 us | 109 us | 28.6 us | 227 | 68 | 1.00 |
| meridian 100 m | hash grid | 125 us | 254 us | 104 us | 227 | 25 | 1.00 |
| meridian 100 m | flat keys | 830 us | 1.4 ms | 978 us | 227 | 11,472 | 1.00 |
| meridian 100 m | flat keys 4 cells untested | 880 us | 933 us | 881 us | 227 | 43,972 | 43,972 |
| meridian 100 m | packed R-tree | 15.8 us | 37.2 us | 8.2 us | 227 | 35 | 1.00 |
| meridian 100 m | full scan | 1.1 ms | 1.2 ms | 1.1 ms | 244 | 40,935 | 1.00 |
| place 100,000 m | GeoTrie | 2.4 us | 71.2 us | 8.4 us | 113,277 | 1.02 | 1.01 |
| place 100,000 m | GeoTrie frozen | 2.3 us | 68.1 us | 8.4 us | 113,277 | 1.02 | 1.01 |
| place 100,000 m | dense grid | 3.2 us | 66.8 us | 9.0 us | 113,277 | 1.01 | 1.01 |
| place 100,000 m | hash grid | 142 us | 11.8 ms | 279 us | 113,277 | 1.01 | 1.01 |
| place 100,000 m | flat keys | 7.0 us | 488 us | 49.6 us | 113,277 | 1.14 | 1.01 |
| place 100,000 m | flat keys 4 cells untested | 4.3 us | 882 us | 17.0 us | 113,277 | 1.94 | 1.94 |
| place 100,000 m | packed R-tree | 2.5 us | 67.3 us | 8.1 us | 113,277 | 1.01 | 1.01 |
| place 100,000 m | full scan | 1.3 ms | 5.0 ms | 2.1 ms | 152,382 | 66 | 1.00 |
| polar 100,000 m | GeoTrie | 708 ns | 14.0 us | 1.8 us | 7,988 | 1.26 | 1.12 |
| polar 100,000 m | GeoTrie frozen | 500 ns | 11.9 us | 1.7 us | 7,988 | 1.26 | 1.12 |
| polar 100,000 m | dense grid | 958 ns | 7.8 us | 1.2 us | 7,988 | 1.12 | 1.12 |
| polar 100,000 m | hash grid | 1.5 ms | 15.0 ms | 3.4 ms | 7,988 | 1.12 | 1.12 |
| polar 100,000 m | flat keys | 4.6 us | 496 us | 81.9 us | 7,988 | 27 | 1.12 |
| polar 100,000 m | flat keys 4 cells untested | 5.8 us | 928 us | 180 us | 7,988 | 249 | 249 |
| polar 100,000 m | packed R-tree | 583 ns | 24.2 us | 2.0 us | 7,988 | 1.17 | 1.12 |
| polar 100,000 m | full scan | 1.2 ms | 2.9 ms | 1.4 ms | 7,692 | 1,453 | 1.09 |
| place 1,000,000 m | GeoTrie | 17.3 us | 86.0 us | 19.7 us | 192,934 | 1.08 | 1.06 |
| place 1,000,000 m | GeoTrie frozen | 16.0 us | 84.3 us | 19.6 us | 192,934 | 1.08 | 1.06 |
| place 1,000,000 m | dense grid | 37.7 us | 99.9 us | 27.4 us | 192,934 | 1.06 | 1.06 |
| place 1,000,000 m | hash grid | 9.0 ms | 21.9 ms | 9.6 ms | 192,934 | 1.06 | 1.06 |
| place 1,000,000 m | flat keys | 76.0 us | 492 us | 133 us | 192,934 | 1.78 | 1.06 |
| place 1,000,000 m | flat keys 4 cells untested | 35.1 us | 900 us | 102 us | 192,934 | 6.84 | 6.84 |
| place 1,000,000 m | packed R-tree | 18.5 us | 79.9 us | 19.3 us | 192,934 | 1.07 | 1.06 |
| place 1,000,000 m | full scan | 2.4 ms | 4.9 ms | 2.7 ms | 201,170 | 50 | 1.06 |
| polar 1,000,000 m | GeoTrie | 12.0 us | 30.5 us | 10.0 us | 84,227 | 1.30 | 1.24 |
| polar 1,000,000 m | GeoTrie frozen | 11.6 us | 29.2 us | 9.9 us | 84,227 | 1.30 | 1.24 |
| polar 1,000,000 m | dense grid | 11.7 us | 31.6 us | 9.0 us | 84,227 | 1.25 | 1.24 |
| polar 1,000,000 m | hash grid | 11.4 ms | 11.7 ms | 11.4 ms | 84,227 | 1.24 | 1.24 |
| polar 1,000,000 m | flat keys | 483 us | 494 us | 422 us | 84,227 | 13 | 1.24 |
| polar 1,000,000 m | flat keys 4 cells untested | 851 us | 911 us | 867 us | 84,227 | 119 | 119 |
| polar 1,000,000 m | packed R-tree | 13.3 us | 37.4 us | 10.7 us | 84,227 | 1.26 | 1.24 |
| polar 1,000,000 m | full scan | 2.7 ms | 3.2 ms | 2.4 ms | 84,227 | 119 | 1.24 |

## tokyo-streets, changes

| Engine | Change | p50 | p99 | Worst | Mean |
|---|---|---:|---:|---:|---:|
| GeoTrie | add | 41 ns | 509 ns | 1.0 ms | 98 ns |
| GeoTrie | remove added | 83 ns | 317 ns | 7.9 us | 94 ns |
| GeoTrie | move (remove and add) |  |  |  | 185 ns |
| GeoTrie | compact (whole index) |  |  |  | 30 ms |
| B-tree of keys | add | 233 ns | 550 ns | 31.7 us | 262 ns |
| B-tree of keys | remove added | 206 ns | 413 ns | 19.1 us | 221 ns |
| B-tree of keys | move (remove and add) |  |  |  | 604 ns |
| hash grid of arrays | add | 1 ns | 96 ns | 31.5 us | 20 ns |
| hash grid of arrays | remove added | 95 ns | 359 ns | 21.2 us | 110 ns |
| hash grid of arrays | move (remove and add) |  |  |  | 160 ns |
| SQLite R-tree | add | 3.4 us | 24.6 us | 73.3 us | 3.9 us |
| SQLite R-tree | remove added | 4.3 us | 7.0 us | 80.1 us | 4.5 us |
| LevelDB binary keys | add | 1.8 us | 2.6 us | 46.8 us | 1.8 us |
| LevelDB binary keys | remove added | 1.8 us | 2.5 us | 1.2 ms | 1.9 us |
| one sorted array | add | 166 us | 330 us | 378 us | 166 us |
| GeoTrie | add from empty in random order |  |  |  | 80 ns |

| Engine | When | 200 m search | 2 km search | Bytes per place |
|---|---|---:|---:|---:|
| GeoTrie | built | 385 ns | 5.4 us | 14.1 |
| GeoTrie | after moving every place | 386 ns | 6.4 us | 20.2 |
| GeoTrie | compacted | 335 ns | 5.3 us | 14.1 |
| B-tree of keys | built | 6.8 us | 409 us |  |
| B-tree of keys | after moving every place | 6.8 us | 434 us |  |
| hash grid of arrays | built | 880 ns | 26.4 us |  |
| hash grid of arrays | after moving every place | 788 ns | 25.7 us |  |
| SQLite R-tree | built | 41.4 us | 2.3 ms | 60.0 |
| LevelDB binary keys | built | 28.7 us | 1.6 ms | 19.1 |
| GeoTrie | added one by one | 370 ns | 6.0 us | 16.3 |

## world, changes

| Engine | Change | p50 | p99 | Worst | Mean |
|---|---|---:|---:|---:|---:|
| GeoTrie | add | 42 ns | 734 ns | 777 us | 104 ns |
| GeoTrie | remove added | 83 ns | 292 ns | 8.0 us | 86 ns |
| GeoTrie | move (remove and add) |  |  |  | 172 ns |
| GeoTrie | compact (whole index) |  |  |  | 29 ms |
| B-tree of keys | add | 209 ns | 458 ns | 23.0 us | 233 ns |
| B-tree of keys | remove added | 208 ns | 402 ns | 8.6 us | 216 ns |
| B-tree of keys | move (remove and add) |  |  |  | 536 ns |
| hash grid of arrays | add | 42 ns | 222 ns | 11.8 us | 50 ns |
| hash grid of arrays | remove added | 42 ns | 250 ns | 9.3 us | 74 ns |
| hash grid of arrays | move (remove and add) |  |  |  | 178 ns |
| SQLite R-tree | add | 3.5 us | 36.6 us | 122 us | 4.2 us |
| SQLite R-tree | remove added | 4.5 us | 12.1 us | 213 us | 5.0 us |
| LevelDB binary keys | add | 1.8 us | 4.0 us | 57.2 us | 1.9 us |
| LevelDB binary keys | remove added | 2.0 us | 3.9 us | 424 us | 2.1 us |
| one sorted array | add | 165 us | 397 us | 733 us | 170 us |
| GeoTrie | add from empty in random order |  |  |  | 107 ns |

| Engine | When | 200 m search | 2 km search | Bytes per place |
|---|---|---:|---:|---:|
| GeoTrie | built | 86 ns | 165 ns | 14.2 |
| GeoTrie | after moving every place | 86 ns | 173 ns | 20.4 |
| GeoTrie | compacted | 83 ns | 157 ns | 14.2 |
| B-tree of keys | built | 397 ns | 1.7 us |  |
| B-tree of keys | after moving every place | 401 ns | 1.7 us |  |
| hash grid of arrays | built | 77 ns | 370 ns |  |
| hash grid of arrays | after moving every place | 73 ns | 373 ns |  |
| SQLite R-tree | built | 4.2 us | 12.4 us | 57.9 |
| LevelDB binary keys | built | 2.6 us | 8.1 us | 20.8 |
| GeoTrie | added one by one | 94 ns | 178 ns | 16.0 |

## world-10, changes

| Engine | Change | p50 | p99 | Worst | Mean |
|---|---|---:|---:|---:|---:|
| GeoTrie | add | 250 ns | 1.2 us | 7.6 ms | 477 ns |
| GeoTrie | remove added | 209 ns | 458 ns | 12.9 us | 214 ns |
| GeoTrie | move (remove and add) |  |  |  | 324 ns |
| GeoTrie | compact (whole index) |  |  |  | 236 ms |
| B-tree of keys | add | 458 ns | 958 ns | 14.0 us | 481 ns |
| B-tree of keys | remove added | 416 ns | 625 ns | 8.2 us | 402 ns |
| B-tree of keys | move (remove and add) |  |  |  | 967 ns |
| hash grid of arrays | add | 42 ns | 292 ns | 10.7 us | 64 ns |
| hash grid of arrays | remove added | 250 ns | 1.0 us | 18.5 us | 269 ns |
| hash grid of arrays | move (remove and add) |  |  |  | 349 ns |
| SQLite R-tree | add | 4.5 us | 38.2 us | 89.7 us | 5.1 us |
| SQLite R-tree | remove added | 6.1 us | 10.3 us | 135 us | 6.5 us |
| LevelDB binary keys | add | 2.0 us | 15.0 us | 4.2 ms | 7.2 us |
| LevelDB binary keys | remove added | 1.7 us | 2.3 us | 8.7 us | 1.8 us |
| one sorted array | add | 1.9 ms | 4.0 ms | 6.1 ms | 1.9 ms |
| GeoTrie | add from empty in random order |  |  |  | 186 ns |

| Engine | When | 200 m search | 2 km search | Bytes per place |
|---|---|---:|---:|---:|
| GeoTrie | built | 144 ns | 532 ns | 14.2 |
| GeoTrie | after moving every place | 148 ns | 831 ns | 18.1 |
| GeoTrie | compacted | 141 ns | 521 ns | 14.2 |
| B-tree of keys | built | 733 ns | 22.7 us |  |
| B-tree of keys | after moving every place | 755 ns | 20.8 us |  |
| hash grid of arrays | built | 275 ns | 2.5 us |  |
| hash grid of arrays | after moving every place | 233 ns | 2.1 us |  |
| SQLite R-tree | built | 6.4 us | 92.7 us | 60.1 |
| LevelDB binary keys | built | 3.9 us | 71.9 us | 20.4 |
| GeoTrie | added one by one | 144 ns | 800 ns | 16.4 |

Host load average during the trials: 3.1 to 12.0, on ten cores.
