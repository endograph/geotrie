// Runs the unmodified 2014 GeoTrie on an in-memory sorted store and shows each bug happening.
// ORIGINAL=/path/to/the-2014-geotrie node original.js   (see original.sh, which fetches and pins it)
const { Readable } = require('stream')
const path = require('path')
const GeoTrie = require(path.resolve(process.env.ORIGINAL))
const geo = GeoTrie.geohash

function store () { // the slice of the LevelDB API that index.js uses, logging every range it asks for
  const keys = new Set(); const ranges = []; const deleted = []
  return {
    keys, ranges, deleted,
    put (k, v, fn) { keys.add(k); fn && fn() },
    del (k, fn) { deleted.push(k); keys.delete(k); fn && fn() },
    createReadStream (o) {
      ranges.push([o.gte, o.lte])
      return Readable.from([...keys].filter(k => k >= o.gte && k <= o.lte).sort())
    }
  }
}
const search = (db, pos, opts) => new Promise((resolve, reject) => {
  const out = []
  GeoTrie(db).createSearchStream(pos, opts).on('data', k => out.push(k.split('~')[1])).on('end', () => resolve(out)).on('error', reject)
})
const side = 180 / 2 ** 16 // latitude side of a resolution-8 cell, degrees; its longitude side is twice that
const cell = geo.decode(geo.encode({ lat: 35.68, lon: 139.76 }).slice(0, 8)) // a cell centre in Tokyo
const at = (dlat, dlon) => ({ lat: cell.lat + dlat * side, lon: cell.lon + dlon * 2 * side })
const only = { maxResolution: 8, minResolution: 8 }

;(async () => {
  let db = store()
  // 1. The longitude test is reversed: a neighbour is added near the centre, not near the edge.
  await search(db, at(0, 0.45), only)
  console.log(`1. query 0.45 cells east of centre (0.05 from the edge): ${db.ranges.length} range(s), wanted 2`)
  db = store(); await search(db, at(0, 0.05), only)
  console.log(`   query 0.05 cells east of centre (nowhere near it):   ${db.ranges.length} range(s), wanted 1`)
  // 2. Every neighbour range ends at the query's own key. North sorts higher, so its range is empty.
  db = store(); GeoTrie(db).add(at(0.55, 0.3), 'north')
  let got = await search(db, at(0.45, 0.3), only)
  console.log(`2. place 0.10 cells north, just over the edge: found [${got}], wanted [north]`)
  for (const [a, b] of db.ranges) console.log(`   range ${a} .. ${b}${a > b ? '  EMPTY' : ''}`)
  //    South sorts lower, so its range runs on through every cell between the two.
  db = store(); for (let i = 0; i < 20000; i++) GeoTrie(db).add({ lat: 35 + (i % 141) / 141, lon: 139 + (i * 0.618034 % 1) }, 'r' + i)
  let most = 0
  for (let i = 0; i < 200; i++) { const q = { lat: 35 + i / 200, lon: 139.5 }; most = Math.max(most, (await search(db, q, only)).length) }
  console.log(`   most rows returned for four 300 x 500 m cells over 20,000 places in one square degree: ${most}, wanted under 10`)
  // 3. remove() deletes the position object, not the key.
  db = store(); const t = GeoTrie(db); t.add(at(0, 0), 'x'); t.remove(at(0, 0), 'x')
  console.log(`3. after add and remove, ${db.keys.size} key(s) left, wanted 0. del() was called with a ${typeof db.deleted[0]}`)
  // 4. Neighbours are not wrapped at the date line. The hash refuses the out-of-range value.
  //    (Asked for near a cell centre, because bug 1 never looks for one near an edge.)
  const edge = geo.decode(geo.encode({ lat: 0, lon: 179.999 }).slice(0, 8))
  db = store(); let thrown = 'nothing'; process.once('uncaughtException', e => { thrown = e.message })
  GeoTrie(db).createSearchStream({ lat: edge.lat, lon: edge.lon + 0.0001 }, only); await new Promise(resolve => setTimeout(resolve, 50))
  console.log(`4. query in the last cell before longitude 180 threw: ${thrown}`)
  // 5. At full resolution the range ends at "hash~", which sorts before every "hash~reference".
  db = store(); GeoTrie(db).add(at(0, 0), 'here'); got = await search(db, at(0, 0), { maxResolution: 12, minResolution: 12 })
  console.log(`5. searching at resolution 12, the default start, exactly where a place is: found [${got}], wanted [here]`)
  console.log(`   12 characters hold ${geo.encode({ lat: 1, lon: 1 }).length * 2} bits per axis: cells of ${(180 / 2 ** 24 * 111195).toFixed(2)} m by ${(360 / 2 ** 24 * 111195).toFixed(2)} m at the equator`)
  process.exit(0)
})()
