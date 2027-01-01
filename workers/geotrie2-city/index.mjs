// The estimate comes from the incoming connection. Never echo IPs or headers.
const origins = new Set([
  'https://rt2zz.github.io',
  'http://127.0.0.1:4173',
  'http://localhost:4173'
])

export default {
  fetch(request) {
    const origin = request.headers.get('Origin')
    const headers = {'Cache-Control': 'private, no-store', Vary: 'Origin'}
    if (request.method !== 'GET' || !origins.has(origin) || new URL(request.url).pathname !== '/') {
      return new Response(null, {status: 404, headers})
    }
    headers['Access-Control-Allow-Origin'] = origin
    const {city, latitude, longitude} = request.cf ?? {}
    const lat = Number(latitude), lon = Number(longitude)
    if (!city?.trim() || !latitude || !longitude || !(Math.abs(lat)<=90 && Math.abs(lon)<=180)) {
      return new Response(null, {status: 204, headers})
    }
    return Response.json({
      city: city.trim(), lat: Math.round(lat*10)/10, lon: Math.round(lon*10)/10
    }, {headers})
  }
}
