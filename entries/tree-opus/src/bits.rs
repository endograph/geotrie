//! Lossless frame-of-reference columns, chosen per leaf.

/// Highest decimal scale whose integers stay below 2^53 at ±180 degrees.
const DECIMALS: usize = 13;
const POW: [f64; DECIMALS + 1] =
    [1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13];
/// Column mode for raw doubles mapped to ordered integers.
const DOUBLE: u8 = 255;

fn ordered(i: i64) -> i64 {
    i ^ ((i >> 63) as u64 >> 1) as i64
}

/// `width` bits each at any bit offset need at most 57 bits to fit one load.
pub fn width(range: u64) -> u8 {
    let w = 64 - range.leading_zeros();
    if w > 57 { 64 } else { w as u8 }
}

pub fn put(out: &mut Vec<u8>, width: u8, values: impl Iterator<Item = u64>) {
    let (mut acc, mut n) = (0u128, 0);
    for v in values {
        acc |= (v as u128) << n;
        n += width as u32;
        while n >= 8 {
            out.push(acc as u8);
            acc >>= 8;
            n -= 8;
        }
    }
    if n > 0 {
        out.push(acc as u8);
    }
}

/// Eight bytes past the column must be readable. The index file ends in padding.
#[inline(always)]
pub fn get(data: &[u8], width: u8, i: usize) -> u64 {
    let bit = i * width as usize;
    let at = bit / 8;
    let word = u64::from_le_bytes(data[at..at + 8].try_into().unwrap());
    if width == 64 { word } else { word >> (bit % 8) & ((1 << width) - 1) }
}

pub struct Column {
    pub mode: u8,
    pub width: u8,
    pub base: i64,
    pub ints: Vec<i64>,
}

/// Try short decimals first. Division rounds correctly, so when i / 10^d
/// reproduces every double here it does so on every IEEE machine.
pub fn fit(values: &[f64]) -> Column {
    let pack = |mode, ints: Vec<i64>| {
        let base = *ints.iter().min().unwrap();
        let range = ints.iter().max().unwrap().wrapping_sub(base) as u64;
        Column { mode, width: width(range), base, ints }
    };
    let raw = pack(DOUBLE, values.iter().map(|v| ordered(v.to_bits() as i64)).collect());
    for d in 0..=DECIMALS {
        let ints: Option<Vec<i64>> = values.iter().map(|v| {
            let i = (v * POW[d]).round();
            (i / POW[d] == *v).then_some(i as i64)
        }).collect();
        if let Some(ints) = ints {
            let short = pack(d as u8, ints);
            return if short.width < raw.width { short } else { raw };
        }
    }
    raw
}

/// Decode values from..to into the front of `out`.
#[inline]
pub fn floats(data: &[u8], mode: u8, width: u8, base: i64, from: usize, out: &mut [f64]) {
    if mode == DOUBLE {
        for (i, v) in out.iter_mut().enumerate() {
            let x = base.wrapping_add(get(data, width, from + i) as i64);
            *v = f64::from_bits(ordered(x) as u64);
        }
    } else {
        let scale = POW[mode as usize];
        for (i, v) in out.iter_mut().enumerate() {
            *v = (base + get(data, width, from + i) as i64) as f64 / scale;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn columns_are_lossless() {
        let cases: &[&[f64]] = &[
            &[37.77, 37.7749, 37.8], &[0.0], &[-1e-300, 0.0, 180.0], &[-122.41941234567891, -122.4],
            &[-90.0, 90.0], &[1.0 / 3.0, 1.0 / 7.0, -1.0 / 3.0], &[5e-324, -5e-324], &[-179.9999999999999, 1e-13],
        ];
        for v in cases {
            let c = fit(v);
            let mut data = vec![];
            put(&mut data, c.width, c.ints.iter().map(|i| i.wrapping_sub(c.base) as u64));
            data.extend([0; 8]);
            let mut out = vec![9.0; v.len()];
            floats(&data, c.mode, c.width, c.base, 0, &mut out);
            assert_eq!(&out, v);
        }
    }
}
