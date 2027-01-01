// The header link scrolls to the explainer and starts it. Without this script it still jumps there.
document.getElementById('watch').onclick = event => {
  event.preventDefault()
  const video = document.querySelector('#video video')
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches
  video.scrollIntoView({block: 'center', behavior: still ? 'auto' : 'smooth'})
  video.focus({preventScroll: true})
  video.play().catch(() => {}) // The controls still work if the browser refuses.
}
