// Miniature reliefs, not a live activity feed. Vents sit on nearby solid crust;
// horizontal and vertical dimensions are exaggerated for a 500px globe.
function volcanoShow(gl,planet) {
  // Styles describe the animation. Dates refer to the latest eruptive
  // period, which may differ from the historical event illustrated.
  const sites = [
    {
      name:'Mount St. Helens', lat:46.20, lon:-122.18, type:'blast',
      landform:'Stratovolcano', style:'Lateral blast (1980)',
      last:'Oct 2004 – Jan 2008', gvp:321050
    },
    {
      name:'Kīlauea', lat:19.41, lon:-155.29, type:'shield',
      landform:'Shield volcano', style:'Hawaiian lava fountains',
      last:'Began 23 Dec 2024', gvp:332010
    },
    {
      name:'Mount Etna', lat:37.75, lon:15, type:'cone',
      landform:'Stratovolcano', style:'Summit lava fountain',
      last:'Began 14 Jun 2026', gvp:211060
    },
    {
      name:'Sakurajima', lat:31.59, lon:130.66, type:'ash',
      landform:'Stratovolcano', style:'Vulcanian ash explosion',
      last:'Began 25 Mar 2017', gvp:282080
    },
    {
      name:'Villarrica', lat:-39.42, lon:-71.94, type:'snow',
      landform:'Stratovolcano', style:'Strombolian lava bursts',
      last:'Began 21 Feb 2026', gvp:357120
    },
    {
      name:'Piton de la Fournaise', lat:-21.24, lon:55.71, type:'shield',
      landform:'Shield volcano', style:'Lava fountain',
      last:'13 Feb–12 Apr 2026', gvp:233020
    },
    {
      name:'Fagradalsfjall', lat:63.89, lon:-22.27, type:'fissure',
      landform:'Fissure system', style:'Basaltic fissure eruption',
      last:'10 Jul – 5 Aug 2023', gvp:371032
    },
    {
      name:'Mount Ruapehu', lat:-39.28, lon:175.57, type:'ash',
      landform:'Stratovolcano', style:'Phreatic steam blast',
      last:'25 Sep 2007', gvp:241100
    }
  ]

  const info=planet.parentElement.querySelector('.volcano-info')
  const line=info.querySelector('.volcano-line')
  const profile=line.querySelector('a')
  const facts=line.querySelector('span')
  const arrows=info.querySelectorAll('button')
  const discovered=[]
  let current
  function describe(site) {
    for (const arrow of arrows) arrow.hidden=discovered.length<2
    if (current===site) return
    current=site
    profile.textContent=site.name+' ↗'
    profile.href='https://volcano.si.edu/volcano.cfm?vn='+site.gvp
    profile.title=site.name+' · Smithsonian Global Volcanism Program'
    facts.textContent=' · '+site.landform+' · '+site.style+' · '+site.last
    facts.title='Volcano type · Eruption shown · Latest eruption through Dec 2026'
    info.hidden=false
    line.scrollLeft=0
  }
  arrows.forEach((button,i)=>{
    button.addEventListener('click',()=>{
      const count=discovered.length
      describe(discovered[(discovered.indexOf(current)+(i ? 1 : -1)+count)%count])
    })
  })
  const clamp = x=>Math.min(1,Math.max(0,x))
  const tau = 2*Math.PI
  let program, particleBuffer, uniforms
  function init() {
    program=gl.createProgram()
    function shader(type,source) {
      const s=gl.createShader(type)
      gl.shaderSource(s,source)
      gl.compileShader(s)
      if (!gl.getShaderParameter(s,gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(s))
      gl.attachShader(program,s)
      gl.deleteShader(s)
    }
    shader(gl.VERTEX_SHADER,`
      attribute vec3 position;
      attribute vec4 color;
      attribute float diameter;
      uniform vec3 anchor;
      uniform mat3 basis;
      uniform float scale, pixels;
      varying vec4 ink;
      void main(){
        vec3 p=anchor+scale*(basis*position);
        gl_Position=vec4(p.xy,1.-1.35*p.z,1.);
        gl_PointSize=max(1.,diameter*scale*pixels);
        ink=color;
      }`)
    shader(gl.FRAGMENT_SHADER,`
      precision mediump float;
      uniform int mode;
      varying vec4 ink;
      void main(){
        vec4 c=ink;
        if(mode!=0){
          vec2 xy=gl_PointCoord*2.-1.;
          float rr=dot(xy,xy);
          if(mode==1){
            // A soft, side-lit puff with a dense core.
            c.rgb*=.97-.24*xy.x-.37*xy.y;
            c.a*=1.-smoothstep(.18,1.,rr);
          } else {
            c.a*=.65*exp(-rr*10.)+.35*(1.-smoothstep(.0,1.,rr));
          }
        }
        gl_FragColor=c;
      }`)
    ;['position','color','diameter'].forEach((name,i)=>gl.bindAttribLocation(program,i,name))
    gl.linkProgram(program)
    if (!gl.getProgramParameter(program,gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program))
    uniforms={}
    for (const key of ['anchor','basis','scale','pixels','mode']) uniforms[key]=gl.getUniformLocation(program,key)
    particleBuffer=gl.createBuffer()
  }

  function bind(buffer) {
    gl.bindBuffer(gl.ARRAY_BUFFER,buffer)
    gl.vertexAttribPointer(0,3,gl.FLOAT,false,32,0)
    gl.vertexAttribPointer(1,4,gl.FLOAT,false,32,12)
    gl.vertexAttribPointer(2,1,gl.FLOAT,false,32,28)
  }

  // Local axes are east, north, and height. Radial ridges run down the
  // flanks. The inner rings descend from the rim into the summit crater.
  function terrain(type) {
    const shield=type==='shield' || type==='fissure'
    const height=shield ? .38:type==='blast' ? .96:1.05
    const rim=shield ? .45:type==='blast' ? .33:.18
    const rings=[[1,-.15],[.89,.04],[.65,.28],[rim+.10,.80],[rim,1],[rim*.68,.66],[0,.63]]
    const count=48
    const rows=rings.map(([r,h])=>Array.from({length:count},(_,j)=>{
      const a=tau*j/count
      const ridge=.047*Math.sin(9*a)+.038*Math.cos(15*a)+.019*Math.sin(23*a)
      const breach=type==='blast'?clamp((Math.sin(a)-.52)*3):0
      const radius=r*(1+ridge+.035*Math.sin(3*a))
      return [radius*Math.cos(a),radius*Math.sin(a),
        height*h*(1+ridge-.47*breach)+.014*r*Math.sin(a*11)]
    }))
    const data=[]
    function facet(a,b,c,ring){
      const x=b[0]-a[0],y=b[1]-a[1],z=b[2]-a[2]
      const X=c[0]-a[0],Y=c[1]-a[1],Z=c[2]-a[2]
      const nx=y*Z-z*Y,ny=z*X-x*Z,nz=x*Y-y*X
      const l=.3+.7*Math.max(0,(-.55*nx+.4*ny+.73*nz)/(Math.hypot(nx,ny,nz)||1))
      const snow=(type==='snow'||type==='blast') && a[2]>.57
      const rock=snow?[.91,.95,1]:[.48,.39,.33]
      const rgb=ring===5?[1,.24,.018]:ring===4?[.32,.11,.045]:rock.map(v=>v*l)
      for(const p of [a,b,c])data.push(...p,...rgb,1,1)
    }
    for(let i=0;i<rows.length-1;i++)for(let j=0;j<count;j++){
      const k=(j+1)%count, a=rows[i],b=rows[i+1]
      facet(a[j],a[k],b[j],i)
      if(i<rows.length-2)facet(a[k],b[k],b[j],i)
    }
    return {mesh:new Float32Array(data),vent:height*.72}
  }

  // Stable launch parameters keep particles on continuous trajectories.
  let seed=1543
  const rand=()=>((seed=Math.imul(seed,1664525)+1013904223>>>0)/4294967296)
  const seeds=Array.from({length:540},()=>[rand(),rand(),rand(),rand(),rand()])
  const particles=new Float32Array(seeds.length*8)
  function plume(site,t) {
    const blast=site.type==='blast', ash=blast||site.type==='ash'
    let used=0
    for(const [a,b,c,d,e] of seeds){
      const angle=a*tau
      if(ash) {
        const lateral=blast && b<.46
        const age=t-(lateral ? b*.7 : d*3.1)
        const life=2.4+b*1.9
        if(age<0||age>=life) continue
        const f=age/life
        const spread=(.05+f*.89)*Math.sqrt(c)
        const x=spread*Math.cos(angle)+f*f*.64
        const y=spread*Math.sin(angle)+(lateral?1.6*(1-Math.exp(-age*2)):0)
        const z=site.vent+(lateral ? .22:2.4)*(1-Math.exp(-age*.87))*(.62+.48*e)
        const gray=.37+.32*e+.16*f
        particles.set([x,y,z,gray,gray*.98,gray*.97,.73*(1-f*f),.15+.87*f],used)
      } else {
        const twin=site.name==='Kīlauea'
        const life=.86+.64*b, age=(t+c*life)%life
        const launch=t-age
        if(launch<0 || launch>5.3)continue
        const f=age/life, vent=twin?(e<.72?-.18:.08):0
        const speed=(.12+.96*d*d)*(twin ? .83:1)
        const x=vent+age*speed*Math.cos(angle)+(site.type==='fissure'?e-.5:0)
        const y=age*speed*Math.sin(angle)
        const peak=(1.2+1.05*b)*(1+.24*Math.sin(launch*6))*(twin&&vent>0 ? .46:1)
        const z=site.vent+4*peak*f*(1-f)
        // Hot white at the throat, orange to red as the ejecta cool.
        particles.set([x,y,z,1,.06+.63*(1-f)**3,.012,1-f**4,.07+.17*e],used)
      }
      used+=8
    }
    return used
  }

  // Only a change to the base grid
  // moves it, never a brush stroke or an animation frame.
  let grid
  function setGrid(n,cell,halfWidth) {
    if (grid===n) return
    grid=n
    const order=new Int32Array(n*n)
    for (let d=0;d<n*n;d++) {
      const [x,y]=cell(d,n)
      order[y*n+x]=d
    }
    for (const site of sites) {
      const u=(.5+site.lon/360)*n, v=(.5-site.lat/180)*n
      const col=Math.floor(u), row=Math.floor(v)
      const d=order[row*n+col]
      // A bridge to the preceding or following cell is solid, including
      // across the grid line. Every other side has an inset cut.
      const open=(x,y)=>x>=0 && x<n && y>=0 && y<n && Math.abs(order[y*n+x]-d)===1
      const sx=u-col<.5 ? -1 : 1, sy=v-row<.5 ? -1 : 1
      const across=open(col+sx,row), down=open(col,row+sy)

      // Convert the ridged base's radius into fractions of a cell. On
      // dense grids cap the relief at the available strip width.
      const globeY=.82*Math.PI/n, globeX=2*globeY*Math.cos(site.lat*Math.PI/180)
      const rim=1.08
      site.globeScale=Math.min(.043,halfWidth*Math.min(globeX,globeY)/rim)
      const rx=rim*site.globeScale/globeX
      const ry=rim*site.globeScale/globeY
      let x=Math.abs(u-col-.5), y=Math.abs(v-row-.5)
      if (!across) x=Math.min(x,halfWidth-rx)
      if (!down) y=Math.min(y,halfWidth-ry)
      if (across && down) {
        // At a bend only the inside corner is missing. Push away from
        // its nearest point by just the remaining radius.
        const dx=Math.max(0,halfWidth-x)/rx, dy=Math.max(0,halfWidth-y)/ry
        const distance=Math.hypot(dx,dy)
        if (distance<1) {
          if (!distance) {
            if ((x-halfWidth)/rx<(y-halfWidth)/ry) x=halfWidth-rx
            else y=halfWidth-ry
          } else {
            if (dx) x=halfWidth-rx*dx/distance
            if (dy) y=halfWidth-ry*dy/distance
          }
        }
      }
      site.u=(col+.5+sx*x)/n
      site.v=(row+.5+sy*y)/n
    }
  }

  // Keep a site's mesh after the plume dies down. Repeated eruptions
  // restart the particles without rebuilding or regrowing the mountain.
  let next=27, queued=0
  function trigger() { queued++ }
  function restart() {
    next=27
    queued=0
    for (const site of sites) if (site.buffer) {
      site.born=-Infinity
      site.started=-Infinity
    }
  }
  function erupt(seconds,project) {
    let chosen, best=Infinity
    for (const site of sites) {
      const q=project(site.u,site.v)
      if (q.z<.12) continue
      // Discover new terrain first, then revisit the oldest visible vent.
      const score=site.buffer ? 2+Math.max(0,site.started) :
        Math.abs(q.z-.65)+(sites.indexOf(site)<2 ? 0 : .18)
      if (!chosen || score<best) {
        chosen=site
        best=score
      }
    }
    if (!chosen) return false
    if (!chosen.buffer) {
      if (!program) init()
      const {mesh,vent}=terrain(chosen.type)
      chosen.buffer=gl.createBuffer()
      chosen.count=mesh.length/8
      chosen.vent=vent
      chosen.born=seconds
      gl.bindBuffer(gl.ARRAY_BUFFER,chosen.buffer)
      gl.bufferData(gl.ARRAY_BUFFER,mesh,gl.STATIC_DRAW)
    }
    chosen.started=seconds
    if (!discovered.includes(chosen)) discovered.push(chosen)
    // Keep the link stable while someone is reading or navigating them.
    const reading=info.matches(':hover, :focus-within')
    describe(reading && !queued ? current : chosen)
    return true
  }

  const unit=([x,y,z])=>{
    const length=Math.hypot(x,y,z)||1
    return [x/length,y/length,z/length]
  }
  const cross=([x,y,z],[a,b,c])=>[y*c-z*b,z*a-x*c,x*b-y*a]
  function position(site,q,project,seconds) {
    const east=project(site.u+.0001,site.v)
    const north=project(site.u,site.v-.0001)
    const right=unit([east.x-q.x,east.y-q.y,east.z-q.z])
    const up=unit(cross(right,[north.x-q.x,north.y-q.y,north.z-q.z]))
    const along=cross(up,right)
    const scale=site.globeScale
    const t=clamp((seconds-site.born)/1.65)
    const rise=t*t*(3-2*t)
    const buried=.12*(1-rise)*scale
    gl.uniform3f(uniforms.anchor,.82*q.x-up[0]*buried,.82*q.y-up[1]*buried,.82*q.z-up[2]*buried)
    gl.uniformMatrix3fv(uniforms.basis,false,[...right,...along,...up.map(v=>v*rise)])
    gl.uniform1f(uniforms.scale,scale)
  }

  function draw(seconds,project,size,automatic) {
    if ((queued || (automatic && seconds>=next)) && erupt(seconds,project)) {
      if (queued) queued--
      next=Math.max(next,seconds+12)
    }
    let bound=false
    for (const site of sites) {
      if (!site.buffer) continue
      const q=project(site.u,site.v)
      if (q.z<=0) continue
      if (!bound) {
        gl.useProgram(program)
        for(let i=3;i<8;i++) gl.disableVertexAttribArray(i)
        gl.uniform1f(uniforms.pixels,size*.5)
        bound=true
      }
      position(site,q,project,seconds)
      bind(site.buffer)
      gl.uniform1i(uniforms.mode,0)
      gl.drawArrays(gl.TRIANGLES,0,site.count)

      const age=seconds-site.started
      if (age>=9) continue
      const t=age-(site.started===site.born ? 1.55 : 0)
      if (t<0) continue
      const used=plume(site,t)
      if (!used) continue
      const ash=site.type==='blast'||site.type==='ash'
      gl.uniform1i(uniforms.mode,ash?1:2)
      gl.enable(gl.BLEND)
      gl.blendFunc(gl.SRC_ALPHA,ash?gl.ONE_MINUS_SRC_ALPHA:gl.ONE)
      gl.depthMask(false)
      bind(particleBuffer)
      gl.bufferData(gl.ARRAY_BUFFER,particles.subarray(0,used),gl.STREAM_DRAW)
      gl.drawArrays(gl.POINTS,0,used/8)
      gl.depthMask(true)
      gl.disable(gl.BLEND)
    }
    return bound
  }
  return {draw,setGrid,trigger,restart,playing:seconds=>queued || sites.some(s=>seconds-s.started<9)}
}
