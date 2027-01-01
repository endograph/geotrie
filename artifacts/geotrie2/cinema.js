// The interactive scenes use the separate native query service in reel/live.
(() => {
  const launch=document.getElementById('cinema')
  const dialog=document.getElementById('theater')
  const screen=dialog.querySelector('.screen')
  const status=screen.querySelector('p')
  const origin='http://127.0.0.1:4187'
  let frame, timeout

  function close() {
    dialog.close()
  }
  dialog.querySelector('button').onclick=close
  dialog.addEventListener('close',()=>{
    clearTimeout(timeout)
    frame?.remove()
    frame=null
  })
  window.addEventListener('message',event=>{
    if (event.origin!==origin || event.source!==frame?.contentWindow) return
    if (event.data==='earth-exit') close()
    if (event.data==='earth-ready') {
      clearTimeout(timeout)
      frame.classList.add('ready')
      frame.focus()
    }
  })
  launch.onclick=()=>{
    if (dialog.open) return
    dialog.showModal()
    status.textContent='Loading interactive Earth…'
    frame=document.createElement('iframe')
    frame.title='GeoTrie2 interactive scenes'
    frame.allow='autoplay; geolocation'
    const sound=document.getElementById('sound').getAttribute('aria-pressed')
    frame.src=origin+'/scenes.html?embedded=1&sound='+sound
    screen.append(frame)
    timeout=setTimeout(()=>{
      status.textContent='Interactive Earth is taking longer than expected. Check that the local player is running on port 4187.'
    },15000)
  }
})()
