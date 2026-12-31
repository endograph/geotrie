//! Deterministic random numbers and little-endian fields.

/// splitmix64. The compiler uses it for probes, so equal input gives equal files.
pub struct Rng(pub u64);

impl Rng {
    pub fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E3779B97F4A7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58476D1CE4E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D049BB133111EB);
        z ^ (z >> 31)
    }

    pub fn unit(&mut self) -> f64 {
        (self.next() >> 11) as f64 / (1u64 << 53) as f64
    }

    pub fn below(&mut self, n: usize) -> usize {
        ((self.next() as u128 * n as u128) >> 64) as usize
    }
}

#[inline(always)]
pub fn u64_at(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().unwrap())
}

#[inline(always)]
pub fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

/// Bits needed for values 0..=max. Above 56 a value would straddle nine bytes,
/// so such columns fall back to whole words.
pub fn width(max: u64) -> usize {
    let w = 64 - max.leading_zeros() as usize;
    if w > 56 { 64 } else { w }
}

/// Append fixed-width values, padded to a byte.
pub fn pack(out: &mut Vec<u8>, w: usize, values: impl Iterator<Item = u64>) {
    let (mut acc, mut have) = (0u128, 0);
    for v in values {
        acc |= (v as u128) << have;
        have += w;
        while have >= 8 {
            out.push(acc as u8);
            acc >>= 8;
            have -= 8;
        }
    }
    if have > 0 {
        out.push(acc as u8);
    }
}

pub fn packed_len(w: usize, n: usize) -> usize {
    (w * n).div_ceil(8)
}

/// Value i of a packed column starting at byte `at`. The file ends with eight
/// spare bytes, so the unaligned word read stays in bounds.
#[inline(always)]
pub fn unpack(b: &[u8], at: usize, w: usize, i: usize) -> u64 {
    if w == 0 {
        return 0;
    }
    let bit = i * w;
    (u64_at(b, at + bit / 8) >> (bit % 8)) & (u64::MAX >> (64 - w))
}

/// Values start..start+out.len() of a packed column.
#[inline]
pub fn unpack_run(b: &[u8], at: usize, w: usize, start: usize, out: &mut [u64]) {
    if w == 0 {
        return out.fill(0);
    }
    let mask = u64::MAX >> (64 - w);
    let b = &b[at..at + (start + out.len()) * w / 8 + 8];
    let mut bit = start * w;
    for v in out {
        *v = (u64_at(b, bit / 8) >> (bit % 8)) & mask;
        bit += w;
    }
}

pub fn checksum(b: &[u8]) -> u64 {
    let mut h = 0xcbf29ce484222325u64 ^ b.len() as u64;
    let mut chunks = b.chunks_exact(8);
    for c in &mut chunks {
        h = (h ^ u64::from_le_bytes(c.try_into().unwrap())).wrapping_mul(0x9E3779B97F4A7C15);
        h ^= h >> 29;
    }
    for &c in chunks.remainder() {
        h = (h ^ c as u64).wrapping_mul(0x100000001b3);
    }
    h
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn packing_round_trips_every_width() {
        let mut g = Rng(3);
        for w in (0..=56).chain([64]) {
            let mask = if w == 0 { 0 } else { u64::MAX >> (64 - w) };
            let v: Vec<u64> = (0..97).map(|_| g.next() & mask).collect();
            let mut b = vec![9; 5];
            pack(&mut b, w, v.iter().copied());
            assert_eq!(b.len(), 5 + packed_len(w, v.len()));
            b.extend([0xff; 8]);
            let mut out = vec![1; 60];
            unpack_run(&b, 5, w, 30, &mut out);
            assert_eq!(out, v[30..90]);
            assert!((0..97).all(|i| unpack(&b, 5, w, i) == v[i]));
        }
    }
}
