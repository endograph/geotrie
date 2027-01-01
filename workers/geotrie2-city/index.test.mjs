import test from 'node:test'
import assert from 'node:assert/strict'
import worker from './index.mjs'

const origin = 'http://127.0.0.1:4173'
const estimate = {city:'Seattle',latitude:'47.6062',longitude:'-122.3321'}
function lookup(cf, caller=origin) {
  const req = new Request('https://example.com/', {headers: {Origin:caller}})
  return worker.fetch(Object.assign(req, {cf}))
}

test('returns only the rounded estimate, never a reusable response', async () => {
  const result = lookup({...estimate, country:'US', postalCode:'98101'})
  assert.deepEqual(await result.json(), {city:'Seattle',lat:47.6,lon:-122.3})
  assert.equal(result.headers.get('Access-Control-Allow-Origin'),origin)
  assert.match(result.headers.get('Cache-Control'),/no-store/)
})
test('missing or invalid data falls back to the unmarked globe', () => {
  for (const cf of [undefined, {}, {...estimate,city:null}, {...estimate,latitude:'94'}, {...estimate,longitude:'invalid'}]) {
    assert.equal(lookup(cf).status,204)
  }
})
test('only permits the site and local previews', () => {
  assert.equal(lookup(estimate,'https://rt2zz.github.io').status,200)
  assert.equal(lookup(estimate,'https://example.org').status,404)
})
