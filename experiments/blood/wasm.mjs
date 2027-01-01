import fs from 'node:fs'
const dir = process.argv[2], shapes = ['sphere', 'urban', 'roads', 'uniform', 'clustered', 'surface']
const mods = process.argv.slice(3).map(f => ({ f, m: new WebAssembly.Module(fs.readFileSync(f)) }))
console.log('shape,' + mods.map(m => m.f + '_ns,wrong').join(','))
for (const s of shapes) {
  const bin = fs.readFileSync(`${dir}/${s}.bin`), [nn, nl, n, nq] = new Uint32Array(bin.buffer, bin.byteOffset, 4)
  const body = bin.subarray(16), sizes = [48, nn * 256, nl * 176, n * 24, nq * 24, nq * 8, nq * 44]
  const runs = mods.map(({ m }) => {
    const stub = {}; for (const i of WebAssembly.Module.imports(m)) (stub[i.module] ??= {})[i.name] = () => { throw Error('import ' + i.name) }
    const e = new WebAssembly.Instance(m, stub).exports; (e._initialize ?? e.__wasm_call_ctors)?.()
    const base = e.memory.grow(Math.ceil((body.length + 4096) / 65536) + 1) * 65536, at = []; let p = base, from = 0
    for (const z of sizes) { new Uint8Array(e.memory.buffer, p, z).set(body.subarray(from, from + z)); at.push(p); from += z; p = (p + z + 63) & ~63 }
    const r2 = new Float64Array(e.memory.buffer, at[5], nq), out = at[6], f = e.geo_search3 ?? e.geo_cpp3
    new Uint8Array(e.memory.buffer, out, nq * 44).fill(0)
    const counts = new Uint32Array(nq)
    return { best: 1e9, pass() {
      const t = performance.now()
      for (let i = 0; i < nq; i++) counts[i] = f(at[1], nn, at[2], nl, at[3], n * 3, at[0], at[4] + i * 24, 3, r2[i], out + i * 44, 10)
      this.best = Math.min(this.best, (performance.now() - t) * 1e6 / nq)
    }, wrong() {
      const want = new Uint32Array(Uint8Array.from(body.subarray(body.length - nq * 44)).buffer), got = new Uint32Array(e.memory.buffer, out, nq * 11); let bad = 0
      for (let i = 0; i < nq; i++) { let ok = counts[i] === want[i * 11 + 10]; for (let k = 0; k < want[i * 11 + 10]; k++) ok &&= got[i * 11 + k] === want[i * 11 + k]; bad += !ok } return bad
    } }
  })
  for (let i = 0; i < 24; i++) for (let k = 0; k < runs.length; k++) runs[(i + k) % runs.length].pass()
  console.log([s, ...runs.flatMap(r => [r.best.toFixed(0), r.wrong()])].join(','))
}
