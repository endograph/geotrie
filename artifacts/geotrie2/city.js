// One optional estimate per page load. Neither the address nor the result
// is saved in the browser. Slow or incomplete lookups use the default globe.
async function estimateCity() {
  const controller = new AbortController()
  const timeout = setTimeout(() => controller.abort(), 1100)
  try {
    const response = await fetch('https://geotrie2-city.ztstory.workers.dev/', {
      credentials: 'omit', referrerPolicy: 'no-referrer', cache: 'no-store',
      signal: controller.signal
    })
    if (response.status !== 200) return null
    const {city, lat, lon} = await response.json()
    if (typeof city !== 'string' || !city.trim() || !Number.isFinite(lat) ||
        !Number.isFinite(lon) || Math.abs(lat)>90 || Math.abs(lon)>180) return null
    return {city, lat, lon}
  } catch {
    return null
  } finally {
    clearTimeout(timeout)
  }
}

function cityMarker(planet, {city,lat,lon}) {
  const pin = document.createElement('button')
  pin.type = 'button'
  pin.setAttribute('aria-label', 'Approximate location')
  pin.setAttribute('aria-describedby', 'city-details')
  pin.className = 'city-pin'
  const label = document.createElement('span')
  label.id = 'city-details'
  label.setAttribute('role', 'tooltip')
  label.className = 'city-label'
  const coords = document.createElement('small')
  const degrees = (x,positive,negative) => Math.abs(x).toFixed(1)+'° '+(x<0 ? negative : positive)
  coords.textContent = degrees(lat,'N','S')+' · '+degrees(lon,'E','W')
  label.append('≈ '+city, coords)
  pin.append(label)
  pin.hidden = true
  planet.append(pin)
  function reveal(open) {
    label.hidden = !open
    pin.setAttribute('aria-expanded', String(open))
  }
  reveal(false)
  pin.addEventListener('pointerenter', e => {
    if (e.pointerType !== 'touch') reveal(true)
  })
  pin.addEventListener('pointerleave', e => {
    if (e.pointerType !== 'touch' && !pin.matches(':focus-visible')) reveal(false)
  })
  pin.addEventListener('focus', () => {
    if (pin.matches(':focus-visible')) reveal(true)
  })
  pin.addEventListener('blur', () => reveal(false))
  pin.addEventListener('click', e => reveal(e.pointerType === 'touch' ? label.hidden : true))
  document.addEventListener('pointerdown', e => {
    if (!label.hidden && !pin.contains(e.target)) reveal(false)
  })
  document.addEventListener('keydown', e => {
    if (e.key === 'Escape' && !label.hidden) reveal(false)
  })
  function hide() {
    if (!pin.hidden) reveal(false)
    pin.hidden = true
  }
  return {
    u: (lon+180)/360, v: (90-lat)/180,
    show({x,y,z},aspect) {
      if (z<=0) return hide()
      pin.hidden = false
      // Keep the label inside the globe as the pin approaches either limb.
      label.style.transform = 'translateX('+(-50-40*x)+'%)'
      pin.style.left = (50+41*x)+'%'
      pin.style.top = (50-41*y*aspect)+'%'
    },
    hide
  }
}
