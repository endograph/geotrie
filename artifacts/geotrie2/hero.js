(() => {
  const root = document.querySelector('.instrument')
  const canvas = root.querySelector('canvas')
  const get = id => document.getElementById(id)
  const locationEstimate = estimateCity()
  const globe = earthStrip(canvas, () => {
    resolution(order)
    if (reduced.matches) globe.setPhase(1)
    else replay(false)
  }, locationEstimate)
  if (!globe) return
  const reduced = matchMedia('(prefers-reduced-motion: reduce)')
  let order = 4
  function resolution(n) {
    order = n
    get('less').disabled = n === 2
    get('more').disabled = n === 6
    get('grid').value = (2 ** n) + '×' + (2 ** n)
    globe.setOrder(n)
  }
  const sound = get('sound')
  const preference = 'geotrie2.impactSound'
  let context, bufferPromise, source, playId = 0

  function enableSound(enabled) {
    sound.setAttribute('aria-pressed', String(enabled))
    sound.title = enabled ? 'Mute impact' : 'Enable sound and replay'
    if (!enabled) {
      playId++
      source?.stop()
    }
  }
  try {
    enableSound(localStorage.getItem(preference) === 'on')
  } catch { /* Storage is optional in private browsing. */ }

  sound.onclick = () => {
    const enabled = sound.getAttribute('aria-pressed') !== 'true'
    enableSound(enabled)
    try {
      localStorage.setItem(preference, enabled ? 'on' : 'off')
    } catch { /* Keep the in-memory toggle working. */ }
    if (enabled) replay()
  }

  async function playImpact() {
    const id = ++playId
    const contact = performance.now() + (reduced.matches ? 0 : 413)
    source?.stop()
    if (sound.getAttribute('aria-pressed') !== 'true') return
    try {
      context ??= new AudioContext()
      // Only a user gesture can reliably unlock a suspended audio context.
      // Never queue a blocked landing to play on a later, unrelated click.
      if (context.state !== 'running' && navigator.userActivation?.isActive) {
        await context.resume()
      }
      bufferPromise ??= fetch('impact.wav').then(response => {
        if (!response.ok) throw Error('Impact sound unavailable')
        return response.arrayBuffer()
      }).then(data => context.decodeAudioData(data))
      const buffer = await bufferPromise
      if (id !== playId || context.state !== 'running') return
      const remaining = contact-performance.now()
      if (remaining < -80) return
      source = context.createBufferSource()
      source.buffer = buffer
      source.connect(context.destination)
      source.start(context.currentTime + Math.max(0,remaining)/1000)
    } catch (error) {
      bufferPromise = null
      if (id !== playId) return
      enableSound(false)
      sound.title = 'Sound unavailable. Click to retry.'
      console.warn(error)
    }
  }

  let frame
  function replay(resetView = true) {
    cancelAnimationFrame(frame)
    if (resetView) globe.restart()
    const planet = root.querySelector('.planet')
    planet.classList.remove('impact')
    void planet.offsetWidth
    planet.classList.add('impact')
    playImpact()
    const start = performance.now() + (reduced.matches ? 0 : 960)
    function tick(now) {
      const t = Math.max(0, Math.min(1, (now-start)/4900))
      globe.setPhase(t)
      if (t<1) frame=requestAnimationFrame(tick)
    }
    tick(performance.now())
  }
  get('replay').onclick = () => replay()
  get('less').onclick = () => resolution(order - 1)
  get('more').onclick = () => resolution(order + 1)
})()
