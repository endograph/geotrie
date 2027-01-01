// Each Hilbert cell has a central patch and a bridge to each neighbor in
// traversal order. Closing the cuts expands the patches to tile the sphere.
function earthStrip(canvas, onReady, locationEstimate) {
  const gl = canvas.getContext('webgl', {alpha:true, antialias:true})
  // Up to ~80K shared vertices need 32-bit indices.
  if (!gl || !gl.getExtension('OES_element_index_uint')) return null
  const program = gl.createProgram()
  function shader(type, source) {
    const s = gl.createShader(type)
    gl.shaderSource(s, source)
    gl.compileShader(s)
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(s))
    gl.attachShader(program, s)
  }
  shader(gl.VERTEX_SHADER, `
    attribute vec2 original, opened;
    attribute vec3 inherited; // Parent surface UV and exposed edge flag
    attribute float bottom, edge, arrival;
    attribute vec2 transition;
    uniform float phase, elapsed, rotation, tilt, roll;
    varying vec2 uv;
    varying vec3 normal;
    varying float depth, distanceToCut, opening, spark, cut;
    void main() {
      float age = phase*1.045-arrival;
      cut = smoothstep(0.,.018,age);
      opening = cut;
      spark = smoothstep(0.,.005,age)*(1.-smoothstep(.005,.04,age));
      vec2 surface = opened;
      float local = elapsed-abs(transition.x);
      if (transition.x < 0.) {
        surface = mix(opened,original,smoothstep(-.14,0.,local));
        opening *= 1.-smoothstep(-.14,0.,local);
        spark = 0.;
      } else if (transition.x > 0.) {
        // Signed travel time is negative before the brush and positive after.
        float tip = local-abs(transition.y);
        float reveal = smoothstep(0.,.19,tip);
        spark = spark*reveal + opening*.56*smoothstep(0.,.06,tip)*(1.-smoothstep(.06,.24,tip));
        // Move the inherited sides inward to their finer widths. Interior
        // edges start coincident and separate only when the tip reaches them.
        surface = mix(inherited.xy, opened, reveal);
        opening *= mix(max(0.,inherited.z),1.,reveal);
      }
      uv = mix(original, surface, cut);
      // Keep this projection in sync with project() for the city and vents.
      float lat = (.5-uv.y)*3.14159265;
      float lon = (uv.x*2.-1.)*3.14159265+rotation;
      normal = vec3(cos(lat)*sin(lon),sin(lat),cos(lat)*cos(lon));
      mat2 pitch = mat2(cos(tilt),sin(tilt),-sin(tilt),cos(tilt));
      mat2 turn = mat2(cos(roll),sin(roll),-sin(roll),cos(roll));
      normal.yz = pitch*normal.yz;
      normal.xy = turn*normal.xy;
      float foot = bottom*step(.001,opening);
      vec3 p = normal*.82*(1.-foot*.985);
      // The far plane passes through the globe's center, clipping the back
      // half without a discard that would defeat early depth testing.
      gl_Position = vec4(p.xy,1.-1.35*p.z,1.);
      if ((transition.x<0. && local>=0.) || (transition.x>0. && inherited.z<0. && local<0.))
        gl_Position = vec4(2.,2.,2.,1.);
      depth = bottom;
      distanceToCut = edge;
    }
  `)
  shader(gl.FRAGMENT_SHADER, `
    precision highp float;
    uniform sampler2D earth;
    uniform bool wall;
    varying vec2 uv;
    varying vec3 normal;
    varying float depth, distanceToCut, opening, spark, cut;
    void main() {
      vec3 N = normalize(normal);
      float light = max(0.,dot(N,normalize(vec3(-.64,.55,.71))));
      vec3 color;
      if (wall) {
        // A cool broken crust with an incandescent mantle below it.
        float strata = .86+.14*sin(depth*240.+sin(uv.x*67.)*2.);
        float heat = 1.-exp(-depth*13.);
        float ember = .83+.17*sin(uv.x*49.+sin(uv.y*43.)*3.);
        color = vec3(.21,.075,.043)*strata*(.55+light);
        color += vec3(.58,.14,.025)*exp(-depth*95.);
        color += vec3(1.25,.30,.018)*heat*ember;
        color += vec3(.4,.57,.16)*heat*heat*heat;
        color *= smoothstep(0.,.1,opening);
      } else {
        color = texture2D(earth,uv).rgb*(.27+light*1.12);
        color += vec3(.19,.52,1.)*pow(1.-N.z,3.)*(.36+light);
        color += vec3(.015,.036,.068)*cut;
        color += vec3(.35,.087,.012)*exp(-distanceToCut*17.)*opening;
      }
      color += vec3(1.,.58,.17)*spark*(wall ? 1. : exp(-distanceToCut*6.));
      gl_FragColor = vec4(color,1.);
    }
  `)
  gl.linkProgram(program)
  if (!gl.getProgramParameter(program,gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program))
  gl.useProgram(program)
  gl.enable(gl.DEPTH_TEST)
  gl.enable(gl.CULL_FACE)
  gl.disable(gl.DITHER)
  const uniform = name => gl.getUniformLocation(program,name)
  const phaseLoc = uniform('phase'), elapsedLoc = uniform('elapsed'), wallLoc = uniform('wall')
  const rotationLoc = uniform('rotation'), tiltLoc = uniform('tilt')
  const rollLoc = uniform('roll')
  let city = null, tilt = .39, cityArrival = Infinity
  const smooth = t => t*t*(3-2*t)
  const planet = canvas.closest('.planet')
  const eruptions = volcanoShow(gl,planet)
  let showTime=0
  const turnPeriod = 120000 // milliseconds per revolution
  let rotation = -.15, roll = .17, visible = true
  const reduced = matchMedia('(prefers-reduced-motion: reduce)')
  let lastFrame = 0, elapsed = 0, refining = false, animating = false, pending = false
  const vertexBuffer = gl.createBuffer(), indexBuffer = gl.createBuffer()
  gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,indexBuffer)
  const floats = 12 // Per vertex, in the order below.
  const layout = Object.entries({original:2,opened:2,bottom:1,edge:1,arrival:1,transition:2,inherited:3})
    .map(([name,size])=>[gl.getAttribLocation(program,name),size])
  function bindEarth() {
    gl.useProgram(program)
    gl.bindBuffer(gl.ARRAY_BUFFER,vertexBuffer)
    let offset = 0
    for (const [loc,size] of layout) {
      gl.enableVertexAttribArray(loc)
      gl.vertexAttribPointer(loc,size,gl.FLOAT,false,floats*4,offset)
      offset += size*4
    }
  }
  bindEarth()
  let surfaceCount = 0, wallCount = 0, phase = 0, loaded = false, frame = 0

  function cell(d,n) {
    // Start beside the north pole. Rotate each quadrant so the four
    // Hilbert runs join along the same meridian, down and back up.
    n /= 2
    const quadrant = Math.floor(d/(n*n))
    if (quadrant>=2) d = 4*n*n-1-d
    let x = 0, y = 0
    for (let s=1;s<n;s*=2,d>>=2) {
      const a = (d>>1)&1, b = (d^a)&1
      if (!b) {
        if (a) { x=s-1-x; y=s-1-y }
        ;[x,y]=[y,x]
      }
      x+=a*s
      y+=b*s
    }
    return [quadrant<2 ? n-1-y : n+y, x+(quadrant===1 || quadrant===2 ? n : 0)]
  }

  // Same camera as the vertex shader, on a unit sphere.
  function project(u,v) {
    const lat = (.5-v)*Math.PI, lon = (2*u-1)*Math.PI+rotation
    const a = Math.cos(lat)*Math.sin(lon), b = Math.sin(lat), c = Math.cos(lat)*Math.cos(lon)
    const h = b*Math.cos(tilt)-c*Math.sin(tilt)
    return {
      x: a*Math.cos(roll)-h*Math.sin(roll),
      y: h*Math.cos(roll)+a*Math.sin(roll),
      z: b*Math.sin(tilt)+c*Math.cos(tilt)
    }
  }

  // Consecutive children 4d..4d+3 traverse their parent's square in
  // the correct orientation, so refined and coarse runs stay connected.
  let order = 4, points = [], pointer = null, previous = []
  const dirs = [[1,0],[0,1],[-1,0],[0,-1]]
  function refine() {
    // Coalesce pointer samples while a stroke finishes. Keep collecting dwell
    // time so a stationary pointer still progresses to the next level.
    if (animating) {
      pending = true
      return
    }
    const leaves = []
    // One split per stroke, even if dwell samples accumulated during the draw.
    // n²+d uniquely identifies a cell across the power-of-two grids.
    const oldLeaves = new Set(previous.map(c=>c.n*c.n+c.d))
    function visit(d,n,level,canSplit=true) {
      const [x,y] = cell(d,n)
      const u = (x+.5)/n, v = (y+.5)/n
      if (canSplit && points.length && n<256 && level<4) {
        // Measure distance on the sphere so the brush cannot reach through
        // the limb onto the far side.
        const q = project(u,v)
        const radius = .32*Math.pow(.72,level)+2.9/n
        const limit = 1-radius*radius/2
        let hits = 0
        for (const p of points) {
          if (q.x*p.x+q.y*p.y+q.z*p.z > limit && ++hits >= [1,6,13,22][level]) {
            const split = !reduced.matches && phase>0 && oldLeaves.has(n*n+d)
            if (split) pending = true
            for (let j=0;j<4;j++) visit(4*d+j,n*2,level+1,!split)
            return
          }
        }
      }
      leaves.push({u,v,n,d})
    }
    const n = 2**order
    for (let d=0;d<n*n;d++) visit(d,n,0)
    if (leaves.length===previous.length &&
        leaves.every((c,i)=>c.n===previous[i].n && c.d===previous[i].d)) return
    build(leaves)
    previous = leaves
  }

  // Spend most of the drawing time on visible turns. The schedule is
  // based on the coarse path so hover refinement never moves the tip.
  function schedule(n) {
    const times = [0]
    for (let d=0;d<n*n;d++) {
      const [x,y] = cell(d,n)
      const u = (x+.5)/n, v = (y+.5)/n
      times.push(times[d]+(project(u,v).z>0 ? .35+.65*Math.cos((.5-v)*Math.PI) : .045))
    }
    const normalized = times.map(t=>t/times[times.length-1])
    if (city) {
      const col = Math.min(n-1, Math.floor(city.u*n))
      const row = Math.min(n-1, Math.floor(city.v*n))
      for (let d=0;d<n*n;d++) {
        const [x,y] = cell(d,n)
        if (x===col && y===row) {
          cityArrival = (normalized[d]+normalized[d+1])/(2*1.045)
          break
        }
      }
    }
    return normalized
  }

  const halfWidth = .4325 // 13.5% of each cell is cut away.
  // Typed storage is reused between strokes and grows as needed.
  let vertices = new Float32Array(1<<18), surface = new Uint32Array(1<<17), walls = new Uint32Array(1<<16)
  function reserve(array,length) {
    if (length<=array.length) return array
    const larger = new array.constructor(Math.max(length,array.length*2))
    larger.set(array)
    return larger
  }
  function neighbors(cells,i) {
    const {u,v,n} = cells[i]
    return dirs.map(([dx,dy]) => [cells[i-1],cells[i+1]].find(next =>
      next && (next.u-u)*dx+(next.v-v)*dy === .5/n+.5/next.n))
  }

  // Map a finer patch into the old footprint. Leave the incoming and
  // outgoing sides open so the path stays joined to the adjacent patches.
  function footprint(cells,i) {
    const {u,v,n} = cells[i]
    const [east,south,west,north] = neighbors(cells,i)
    return {
      left: u-(west ? .5 : halfWidth)/n, right: u+(east ? .5 : halfWidth)/n,
      top: v-(north ? .5 : halfWidth)/n, bottom: v+(south ? .5 : halfWidth)/n,
      u,v,n
    }
  }

  let times
  function build(cells) {
    const base = 2**order
    // Keep arrival times stable when refreshing the horizon mid-cut.
    times ??= schedule(base)
    let vertexCount = 0
    surfaceCount = wallCount = 0
    // Quads wind counterclockwise from outside the solid, for face culling.
    function quad(a,b,c,d) {
      for (const i of [a,b,c,a,c,d]) surface[surfaceCount++]=i
    }
    // Extrude an exposed edge radially from its two top vertices.
    function face(a,b,lowerA,lowerB) {
      for (const i of [a,b,lowerB,a,lowerB,lowerA]) walls[wallCount++]=i
    }
    // Copy a surface vertex down to the foot of its wall.
    function lower(top) {
      const o = vertexCount*floats
      vertices.copyWithin(o,top*floats,(top+1)*floats)
      vertices[o+4]=1
      return vertexCount++
    }
    const animated = previous.length && !reduced.matches && phase>0
    refining = false
    if (animated) {
      // Each pair of matching path intervals represents one split or merge.
      // Rank just those intervals, skipping the untouched parts of the globe.
      const changes = []
      let a=0, b=0
      while (a<previous.length) {
        const old = previous[a], fresh = cells[b]
        if (old.n===fresh.n) { a++; b++; continue }
        if (old.n<fresh.n) refining = true
        const coarse = old.n<fresh.n ? old : fresh
        const end = (coarse.d+1)/(coarse.n*coarse.n)
        const from=a, to=b
        while (a<previous.length && previous[a].d/previous[a].n**2<end) a++
        while (b<cells.length && cells[b].d/cells[b].n**2<end) b++
        changes.push({from,to,a,b})
      }
      // A brush can cross several disconnected runs of the Hilbert path.
      // Start nearby patches first and trace each run both ways from its
      // closest turn. Merges keep their original order on pointer exit.
      let nearest = Infinity, farthest = 0
      if (pointer && refining) {
        for (const change of changes) {
          if (change.b-change.to === 1) continue
          let distance = Infinity
          for (let j=change.to;j<change.b;j++) {
            const {u,v} = cells[j]
            const q = project(u,v)
            const gap = Math.hypot(q.x-pointer.x,q.y-pointer.y,q.z-pointer.z)
            if (gap<distance) {
              distance=gap
              change.origin=j+.5
            }
          }
          change.distance=distance
          nearest=Math.min(nearest,distance)
          farthest=Math.max(farthest,distance)
        }
      }
      changes.forEach(({from,to,a,b,origin=to,distance},rank)=>{
        const fraction = distance===undefined ? rank/changes.length :
          (distance-nearest)/(farthest-nearest || 1)
        const splitting = b-to>1
        const parent = splitting ? footprint(previous,from) : null
        const swap = splitting ? .001+.50*fraction : .14+.37*fraction
        const span = .16/Math.max(origin-to,b-origin)
        if (!splitting) for (let j=from;j<a;j++) previous[j].swap=-swap
        for (let j=to;j<b;j++) {
          cells[j].parent=parent
          cells[j].swap=swap
          cells[j].delay=(j-origin)*span
          cells[j].span=span
        }
      })
      append(previous,true)
    }
    append(cells,false)
    function append(cells,outgoing) {
      for (let i=0;i<cells.length;i++) {
        const {swap=0,delay=0,span=0} = cells[i]
        if (outgoing && swap>=0) continue

        const {u,v,n,d} = cells[i]
        // Keep both hemispheres resident. A spin only changes uniforms.
        const divisions = (n/base)**2
        const parent = Math.floor(d/divisions)
        const duration = (times[parent+1]-times[parent])/divisions
        const start = times[parent]+(d%divisions)*duration
        const steps = Math.max(2,96/n)
        const half = halfWidth/n
        const link = neighbors(cells,i)
        const parentPatch = cells[i].parent
        const entry = i===0 ? -1 : link.indexOf(cells[i-1])
        const exit = link.indexOf(cells[i+1])
        // Upper bounds: each side adds a row of feet or ports, and each of
        // the two possible bridges adds four more feet.
        const row = steps+1
        vertices = reserve(vertices,(vertexCount+row*row+4*row+8)*floats)
        surface = reserve(surface,surfaceCount+6*(steps*steps+2*steps))
        walls = reserve(walls,wallCount+6*4*steps)
        function emit(ox,oy,x,y,edge,arrival,delay) {
          let px=ox, py=oy, exposed=-1
          if (parentPatch && !outgoing) {
            const p = parentPatch
            const tx = (ox-p.u)*p.n+.5, ty = (oy-p.v)*p.n+.5
            px = p.left+tx*(p.right-p.left)
            py = p.top+ty*(p.bottom-p.top)
            exposed = +(tx===0 || tx===1 || ty===0 || ty===1)
          }
          vertices.set([ox,oy,x,y,0,edge,arrival,swap,delay,px,py,exposed],vertexCount*floats)
          return vertexCount++
        }
        function vertex(x,y) {
          const [ax,ay] = i===0 ? [0,-1] : dirs[entry]
          const [bx,by] = i===cells.length-1 ? [0,-1] : dirs[exit]
          const progress = .5+.22*((bx-ax)*x+(by-ay)*y)
          const edge = Math.min(link[0]?2:1-x,link[1]?2:1-y,
                                link[2]?2:1+x,link[3]?2:1+y,
                                Math.hypot(1-Math.abs(x),1-Math.abs(y)))
          return emit(u+x*.5/n,v+y*.5/n,u+x*half,v+y*half,edge,start+progress*duration,delay+progress*span)
        }
        const grid = Array.from({length:steps+1},(_,j)=>2*j/steps-1)
        const first = vertexCount
        for (const x of grid) for (const y of grid) vertex(x,y)
        const at = (j,k) => first+j*row+k
        for (let j=0;j<steps;j++) for (let k=0;k<steps;k++) {
          quad(at(j,k),at(j,k+1),at(j+1,k+1),at(j+1,k))
        }
        dirs.forEach(([dx,dy],side)=>{
          const next = link[side]
          // Grid vertices along this side, clockwise around the cell.
          const edge = grid.map((_,j) => dx ? at(dx>0 ? steps : 0, dx>0 ? j : steps-j)
                                            : at(dy>0 ? steps-j : j, dy>0 ? steps : 0))
          // A coarse bridge tapers to the fine cell's port at a level change.
          function port(t) {
            const small = next.n>n ? next : cells[i]
            const cx = dx ? u+dx*.5/n : small.u
            const cy = dy ? v+dy*.5/n : small.v
            return emit(cx-dy*t*.5/small.n,cy+dx*t*.5/small.n,
                        cx-dy*t*halfWidth/small.n,cy+dx*t*halfWidth/small.n,1-Math.abs(t),
                        start+(side===entry ? 0 : duration),delay+(side===entry ? 0 : span))
          }
          if (next) {
            const ports = grid.map(port)
            for (let j=0;j<steps;j++) quad(edge[j],edge[j+1],ports[j+1],ports[j])
            // Wall the bridge's two sides, leaving the path open.
            const a=edge[0], b=ports[0], c=ports[steps], d=edge[steps]
            face(a,b,lower(a),lower(b))
            face(c,d,lower(c),lower(d))
          } else {
            const feet = edge.map(lower)
            for (let j=0;j<steps;j++) face(edge[j],edge[j+1],feet[j],feet[j+1])
          }
        })
      }
    }
    gl.bufferData(gl.ARRAY_BUFFER,vertices.subarray(0,vertexCount*floats),gl.DYNAMIC_DRAW)
    gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,(surfaceCount+wallCount)*4,gl.DYNAMIC_DRAW)
    gl.bufferSubData(gl.ELEMENT_ARRAY_BUFFER,0,surface.subarray(0,surfaceCount))
    gl.bufferSubData(gl.ELEMENT_ARRAY_BUFFER,surfaceCount*4,walls.subarray(0,wallCount))
    animating = Boolean(animated)
    elapsed = 0
    lastFrame = performance.now()
    request()
  }

  // A short history of brush samples makes dwell local. Drain the oldest
  // samples first so the fine turns recede behind a moving pointer.
  let timer = 0, settling = false, brushRotation = rotation
  function sample() {
    // Avoid refining a patch that is still racing past the pointer.
    if (inertia && inertia.speed>.12) {
      timer=setTimeout(sample,100)
      return
    }
    settling=false
    timer=0
    points.push(pointer)
    if (points.length>25) points.shift()
    refine()
    if (points.length && !(points.length===25 && points.every(p=>p===pointer))) {
      timer=setTimeout(sample,90)
    }
  }
  function leave() {
    settling=false
    pointer=null
    request()
    // With no active brush, merge the whole trail in a single return stroke.
    clearTimeout(timer)
    timer=0
    if (points.length) {
      points=[]
      refine()
    }
  }
  function coordinates(e) {
    const r=canvas.getBoundingClientRect()
    const x=((e.clientX-r.left)/r.width*2-1)/.82
    const y=(r.height-2*(e.clientY-r.top))/r.width/.82
    return {x,y}
  }
  function move(e) {
    if (!e.isPrimary) return
    const {x,y}=coordinates(e)
    const z=1-x*x-y*y
    if (z<0) return leave()
    brushRotation=rotation
    pointer={x,y,z:Math.sqrt(z)}
    // Let a stroke finish, but wait for 100 ms of stillness before
    // scheduling any finer turns at the new position.
    clearTimeout(timer)
    settling=true
    timer=setTimeout(sample,100)
  }
  const theater=document.getElementById('theater')
  function activate() {
    document.getElementById('cinema').click()
  }
  theater.addEventListener('close',()=>{
    lastFrame=performance.now()
    request()
  })
  // The pointer traces a virtual trackball. Rotating the camera basis
  // in screen space lets an off-center swipe roll the globe as well.
  function rotate({x,y,z},angle) {
    const c=Math.cos(angle), s=Math.sin(angle)
    function turn(p) {
      const dot=(x*p.x+y*p.y+z*p.z)*(1-c)
      return {
        x:c*p.x+s*(y*p.z-z*p.y)+x*dot,
        y:c*p.y+s*(z*p.x-x*p.z)+y*dot,
        z:c*p.z+s*(x*p.y-y*p.x)+z*dot
      }
    }
    // Recover the same yaw, pitch and roll used by the shader.
    const east=turn(project(.75,.5)), north=turn(project(.5,0)), front=turn(project(.5,.5))
    rotation=Math.atan2(-east.z,front.z)
    tilt=Math.atan2(north.z,Math.hypot(north.x,north.y))
    roll=Math.atan2(-north.x,north.y)
    request()
  }
  // Seconds for a fling to decay to 1/e of its initial angular speed.
  const coastTime=4.5
  let down=null, inertia=null
  function drag(e) {
    // Integrate screen displacement rather than clamping the pointer to
    // the silhouette. Even a radial swipe far past the rim keeps turning.
    const dx=(e.clientX-down.x)/down.radius
    const dy=(down.y-e.clientY)/down.radius
    const angle=Math.hypot(dx,dy)
    if (!angle) return
    // The tangential component rolls the globe. Bound its leverage once
    // outside the sphere so the same motion always has the same speed.
    const x=(down.x-down.cx)/down.radius+dx/2
    const y=(down.cy-down.y)/down.radius+dy/2
    const roll=(x*dy-y*dx)/Math.max(1,Math.hypot(x,y))
    const length=Math.hypot(dx,dy,roll)
    const axis={x:-dy/length,y:dx/length,z:roll/length}
    rotate(axis,angle)
    // Preserve the strongest recent part of a trackpad swipe. Fingers
    // often slow to a crawl before the physical click is released.
    const samples=down.samples
    samples.push({axis,angle,start:down.last,end:e.timeStamp})
    while (samples[0].end<e.timeStamp-110) samples.shift()
    down.x=e.clientX
    down.y=e.clientY
    down.last=e.timeStamp

    let vx=0,vy=0,vz=0
    for (const sample of samples) {
      vx+=sample.axis.x*sample.angle
      vy+=sample.axis.y*sample.angle
      vz+=sample.axis.z*sample.angle
    }
    const distance=Math.hypot(vx,vy,vz)
    if (!distance) return
    const mouse=e.pointerType==='mouse'
    const duration=Math.max(mouse ? 55 : 16,e.timeStamp-samples[0].start)
    const speed=Math.min(6,distance*1000/duration*(mouse ? 1.35 : 1))
    const peak=down.peak
    if (mouse && peak) {
      // Ignore lift-off jitter even if a delayed button-up leaves just
      // one or two pixels of travel in the sampling window.
      if (distance*down.radius<6) return
      const reversed=vx*peak.axis.x+vy*peak.axis.y+vz*peak.axis.z<0
      if (e.timeStamp-peak.time<320 && speed<peak.speed &&
          !(reversed && distance*down.radius>12)) return
    }
    down.peak={axis:{x:vx/distance,y:vy/distance,z:vz/distance},speed,time:e.timeStamp}
  }
  function fling(gesture,e) {
    const peak=gesture.peak
    if (!peak || reduced.matches) return
    // Desktop drag locks may deliver button-up long after the swipe.
    // Only touch and pen use lift timing to distinguish a hold from a flick.
    const idle=e.timeStamp-peak.time
    const carry=gesture.mouse ? 1 : 1-smooth(Math.min(1,Math.max(0,(idle-160)/200)))
    const speed=peak.speed*carry
    if (speed<.08) return
    inertia={axis:peak.axis,speed}
    lastFrame=performance.now()
    request()
  }
  function cancelDrag() {
    down=null
    inertia=null
    canvas.classList.remove('dragging')
  }
  canvas.addEventListener('pointerdown',e=>{
    if (!e.isPrimary || e.button!==0) return
    move(e)
    if (!pointer) return
    inertia=null
    const r=canvas.getBoundingClientRect()
    down={id:e.pointerId,mouse:e.pointerType==='mouse',
          x:e.clientX,y:e.clientY,time:e.timeStamp,last:e.timeStamp,samples:[],
          cx:r.left+r.width/2,cy:r.top+r.height/2,radius:r.width*.41}
    canvas.setPointerCapture(e.pointerId)
  })
  function trackDrag(e) {
    if (down && !down.dragging && Math.hypot(e.clientX-down.x,e.clientY-down.y)>7) {
      down.dragging=true
      leave()
      if (animating) setOrder(order)
      canvas.classList.add('dragging')
    }
    if (down.dragging) drag(e)
  }
  canvas.addEventListener('pointermove',e=>{
    if (!e.isPrimary) return
    if (down && down.id===e.pointerId) trackDrag(e)
    if (!down?.dragging) move(e)
  })
  function release(e) {
    if (!down || down.id!==e.pointerId) return
    // Some quick swipes deliver the final position only on button-up.
    if (e.type==='pointerup') trackDrag(e)
    const gesture=down
    cancelDrag()
    if (gesture.dragging) {
      fling(gesture,e)
    } else if (e.type==='pointerup' && !gesture.dragging && e.timeStamp-gesture.time<350 &&
               Math.hypot(e.clientX-gesture.x,e.clientY-gesture.y)<=7) {
      leave()
      activate()
    } else if (e.pointerType!=='mouse') leave()
  }
  canvas.addEventListener('pointerup',release)
  canvas.addEventListener('lostpointercapture',release)
  canvas.addEventListener('pointercancel',cancelDrag)
  window.addEventListener('blur',cancelDrag)
  canvas.addEventListener('keydown',e=>{
    if (!e.repeat && (e.key==='Enter' || e.key===' ')) {
      e.preventDefault()
      activate()
    }
  })
  for (const event of ['pointerleave','pointercancel']) {
    canvas.addEventListener(event,leave)
  }
  window.addEventListener('blur',leave)
  window.addEventListener('keydown',e=>{
    if (theater.open || e.key.toLowerCase()!=='v' || e.repeat || e.altKey || e.ctrlKey || e.metaKey ||
        e.defaultPrevented || e.target.isContentEditable || e.target.matches?.('input,textarea,select') || !visible) return
    eruptions.trigger()
    request()
  })

  function request() {
    if (loaded && visible && !frame) frame=requestAnimationFrame(draw)
  }
  function draw() {
    frame=0
    if (!visible || document.hidden || theater.open) return
    const width=canvas.clientWidth, height=canvas.clientHeight
    if (!width || !height) return
    const size=Math.round(width*Math.min(devicePixelRatio,2))
    if (canvas.width!==size || canvas.height!==size) {
      canvas.width=canvas.height=size
      gl.viewport(0,0,size,size)
    }
    const now = performance.now()
    const dt = Math.max(0,now-lastFrame)
    lastFrame = now
    if (!down && !reduced.matches) {
      const step=Math.min(100,dt)
      if (inertia) {
        const decay=Math.exp(-step/(1000*coastTime))
        rotate(inertia.axis,inertia.speed*coastTime*(1-decay))
        inertia.speed*=decay
        if (inertia.speed<.005) inertia=null
      }
      const spin=2*Math.PI*step/turnPeriod
      rotation=(rotation+spin)%(2*Math.PI)
      request()
    }
    // The marker follows the surface independently of pointer refinement.
    if (city && phase>=cityArrival) city.show(project(city.u,city.v),width/height)
    // A stationary pointer meets fresh terrain as the globe turns.
    if (pointer && !settling && !animating && Math.abs(rotation-brushRotation)>.035) {
      brushRotation=rotation
      refine()
    }
    gl.uniform1f(rollLoc,roll)
    gl.uniform1f(tiltLoc,tilt)
    gl.uniform1f(rotationLoc,rotation)
    // Stretch the reveal to ~2.8 seconds. Retreat at the original speed.
    const speed = refining && pointer ? 1/3 : 1
    elapsed += dt*speed/1000
    gl.uniform1f(elapsedLoc,elapsed)
    gl.uniform1f(phaseLoc,phase)
    gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT)
    // Draw the surface first so its depth hides most of the walls.
    gl.uniform1i(wallLoc,0)
    gl.drawElements(gl.TRIANGLES,surfaceCount,gl.UNSIGNED_INT,0)
    if (phase) {
      gl.uniform1i(wallLoc,1)
      gl.drawElements(gl.TRIANGLES,wallCount,gl.UNSIGNED_INT,surfaceCount*4)
    }
    const automatic=!reduced.matches
    if (automatic || eruptions.playing(showTime)) showTime+=dt/1000
    if (eruptions.draw(showTime,project,size,automatic)) bindEarth()
    if (automatic || eruptions.playing(showTime)) request()
    if (animating && elapsed<.92) request()
    else if (animating) {
      animating=false
      if (!pointer) request()
      if (pending) {
        pending=false
        if (!settling) refine()
      }
    }
  }
  new IntersectionObserver(([entry])=>{
    lastFrame=performance.now()
    visible=entry.isIntersecting
    if (visible) request()
    else leave()
  }).observe(canvas)
  document.addEventListener('visibilitychange',()=>{
    lastFrame=performance.now()
    if (!document.hidden) request()
  })
  reduced.addEventListener('change',()=>{
    inertia=null
    lastFrame=performance.now()
    request()
  })
  new ResizeObserver(request).observe(canvas)
  const img = new Image()
  function orient() {
    // Offset the initial longitude slightly so the visitor rotates toward
    // the center during the cut instead of drifting toward the limb.
    rotation = (.5-city.u)*2*Math.PI-.18
    tilt = (.5-city.v)*Math.PI*.78+.06
  }
  img.onload=async ()=>{
    const estimate = await locationEstimate
    if (estimate) {
      city=cityMarker(canvas.closest('.planet'),estimate)
      orient()
    }
    gl.bindTexture(gl.TEXTURE_2D,gl.createTexture())
    gl.texImage2D(gl.TEXTURE_2D,0,gl.RGB,gl.RGB,gl.UNSIGNED_BYTE,img)
    gl.generateMipmap(gl.TEXTURE_2D)
    loaded=true
    onReady()
    request()
    canvas.closest('.instrument').classList.add('ready')
  }
  img.src='globe.jpg'
  function setOrder(value) {
    order=value
    eruptions.setGrid(2**order,cell,halfWidth)
    times=null
    previous=[]
    pending=false
    animating=false
    refine()
  }
  function restart() {
    cancelDrag()
    roll=.17
    tilt=.39
    rotation=-.15
    showTime=0
    eruptions.restart()
    city?.hide()
    if (city) orient()
    setOrder(order)
  }
  return {restart, setOrder, setPhase(value){if (phase!==value) {phase=value;request()}}}
}
