// Links to the explainer scroll to it and start it. Without this script they still jump there.
function watch(event) {
  event.preventDefault()
  const video = document.querySelector('#video video')
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches
  video.scrollIntoView({block: 'center', behavior: still ? 'auto' : 'smooth'})
  video.focus({preventScroll: true})
  video.play().catch(() => {}) // The controls still work if the browser refuses.
}
for (const link of document.querySelectorAll('.watch')) link.onclick = watch
