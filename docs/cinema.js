// Plays the explainer over the page. Closing it, by button or Escape, pauses the video.
(() => {
  const dialog=document.getElementById('theater')
  const video=dialog.querySelector('video')
  document.getElementById('cinema').onclick=()=>{
    if (dialog.open) return
    dialog.showModal()
    if (video.ended) video.currentTime=0
    video.focus()
    video.play().catch(()=>{}) // The controls still work if autoplay is refused.
  }
  document.getElementById('exit-cinema').onclick=()=>dialog.close()
  dialog.addEventListener('close',()=>video.pause())
})()
