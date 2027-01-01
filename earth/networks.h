#pragma once
// Generated and verified by gen3/point-opus/networks.py; 6 and 15 are checked in test.cpp. Do not edit.
template<int R> EARTH_INLINE void columns(V* k) {
    if constexpr (R == 8) { // 19 exchanges
        cx(k[0],k[2]); cx(k[1],k[3]); cx(k[4],k[6]); cx(k[5],k[7]); cx(k[0],k[4]); cx(k[1],k[5]); cx(k[2],k[6]); cx(k[3],k[7]);
        cx(k[0],k[1]); cx(k[2],k[3]); cx(k[4],k[5]); cx(k[6],k[7]); cx(k[2],k[4]); cx(k[3],k[5]); cx(k[1],k[4]); cx(k[3],k[6]);
        cx(k[1],k[2]); cx(k[3],k[4]); cx(k[5],k[6]);
    }
    else if constexpr (R == 12) { // 39 exchanges
        cx(k[0],k[8]); cx(k[1],k[7]); cx(k[2],k[6]); cx(k[3],k[11]); cx(k[4],k[10]); cx(k[5],k[9]); cx(k[0],k[1]); cx(k[2],k[5]);
        cx(k[3],k[4]); cx(k[6],k[9]); cx(k[7],k[8]); cx(k[10],k[11]); cx(k[0],k[2]); cx(k[1],k[6]); cx(k[5],k[10]); cx(k[9],k[11]);
        cx(k[0],k[3]); cx(k[1],k[2]); cx(k[4],k[6]); cx(k[5],k[7]); cx(k[8],k[11]); cx(k[9],k[10]); cx(k[1],k[4]); cx(k[3],k[5]);
        cx(k[6],k[8]); cx(k[7],k[10]); cx(k[1],k[3]); cx(k[2],k[5]); cx(k[6],k[9]); cx(k[8],k[10]); cx(k[2],k[3]); cx(k[4],k[5]);
        cx(k[6],k[7]); cx(k[8],k[9]); cx(k[4],k[6]); cx(k[5],k[7]); cx(k[3],k[4]); cx(k[5],k[6]); cx(k[7],k[8]);
    }
    else if constexpr (R == 16) { // 60 exchanges
        cx(k[0],k[13]); cx(k[1],k[12]); cx(k[2],k[15]); cx(k[3],k[14]); cx(k[4],k[8]); cx(k[5],k[6]); cx(k[7],k[11]); cx(k[9],k[10]);
        cx(k[0],k[5]); cx(k[1],k[7]); cx(k[2],k[9]); cx(k[3],k[4]); cx(k[6],k[13]); cx(k[8],k[14]); cx(k[10],k[15]); cx(k[11],k[12]);
        cx(k[0],k[1]); cx(k[2],k[3]); cx(k[4],k[5]); cx(k[6],k[8]); cx(k[7],k[9]); cx(k[10],k[11]); cx(k[12],k[13]); cx(k[14],k[15]);
        cx(k[0],k[2]); cx(k[1],k[3]); cx(k[4],k[10]); cx(k[5],k[11]); cx(k[6],k[7]); cx(k[8],k[9]); cx(k[12],k[14]); cx(k[13],k[15]);
        cx(k[1],k[2]); cx(k[3],k[12]); cx(k[4],k[6]); cx(k[5],k[7]); cx(k[8],k[10]); cx(k[9],k[11]); cx(k[13],k[14]); cx(k[1],k[4]);
        cx(k[2],k[6]); cx(k[5],k[8]); cx(k[7],k[10]); cx(k[9],k[13]); cx(k[11],k[14]); cx(k[2],k[4]); cx(k[3],k[6]); cx(k[9],k[12]);
        cx(k[11],k[13]); cx(k[3],k[5]); cx(k[6],k[8]); cx(k[7],k[9]); cx(k[10],k[12]); cx(k[3],k[4]); cx(k[5],k[6]); cx(k[7],k[8]);
        cx(k[9],k[10]); cx(k[11],k[12]); cx(k[6],k[7]); cx(k[8],k[9]);
    }
    else if constexpr (R == 6) { // 12 exchanges
        cx(k[0],k[5]); cx(k[1],k[3]); cx(k[2],k[4]); cx(k[1],k[2]); cx(k[3],k[4]); cx(k[0],k[3]); cx(k[2],k[5]); cx(k[0],k[1]); cx(k[2],k[3]); cx(k[4],k[5]); cx(k[1],k[2]); cx(k[3],k[4]);
    }
    else if constexpr (R == 15) { // 56 exchanges
        cx(k[0],k[13]); cx(k[1],k[12]); cx(k[3],k[14]); cx(k[4],k[8]); cx(k[5],k[6]); cx(k[7],k[11]); cx(k[9],k[10]); cx(k[0],k[5]); cx(k[1],k[7]); cx(k[2],k[9]); cx(k[3],k[4]); cx(k[6],k[13]); cx(k[8],k[14]); cx(k[11],k[12]); cx(k[0],k[1]); cx(k[2],k[3]); cx(k[4],k[5]); cx(k[6],k[8]); cx(k[7],k[9]); cx(k[10],k[11]); cx(k[12],k[13]); cx(k[0],k[2]); cx(k[1],k[3]); cx(k[4],k[10]); cx(k[5],k[11]); cx(k[6],k[7]); cx(k[8],k[9]); cx(k[12],k[14]); cx(k[1],k[2]); cx(k[3],k[12]); cx(k[4],k[6]); cx(k[5],k[7]); cx(k[8],k[10]); cx(k[9],k[11]); cx(k[13],k[14]); cx(k[1],k[4]); cx(k[2],k[6]); cx(k[5],k[8]); cx(k[7],k[10]); cx(k[9],k[13]); cx(k[11],k[14]); cx(k[2],k[4]); cx(k[3],k[6]); cx(k[9],k[12]); cx(k[11],k[13]); cx(k[3],k[5]); cx(k[6],k[8]); cx(k[7],k[9]); cx(k[10],k[12]); cx(k[3],k[4]); cx(k[5],k[6]); cx(k[7],k[8]); cx(k[9],k[10]); cx(k[11],k[12]); cx(k[6],k[7]); cx(k[8],k[9]);
    }
}
