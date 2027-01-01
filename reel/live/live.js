import { LessonClock } from "./lesson-clock.js";
import { imagery } from "./imagery.js";
let tiles,
  sceneShift = 0,
  inspection = null,
  changedOrigin = false;
export function inspectCell(x, y) {
  inspection = [x, y];
  lastFrame = null;
}
export function pickOrigin(x, y) {
  if (t < 22 || t >= 44 || manual) return;
  changedOrigin = true;
  pickPoint(x, y, sceneShift);
}
export function restoreOrigin() {
  if (changedOrigin) {
    changedOrigin = false;
    search(...destination());
  }
  inspection = null;
  lastFrame = null;
}
import { script, drawScene, chapters } from "./scenes.js";
const $ = (id) => document.getElementById(id);
const [earth, ink, play, seek, clock, city, explore, label, title, sub] = [
  "earth",
  "ink",
  "play",
  "seek",
  "clock",
  "city",
  "explore",
  "label",
  "titleLine",
  "sub",
].map($);
const isLesson = !!$("chapters");
const params = new URLSearchParams(location.search);
const embedded = isLesson && window.parent !== window && params.has("embedded");
if (embedded) {
  document.body.classList.add("embedded");
  document.addEventListener("keydown", (event) => {
    if (event.key === "Escape") parent.postMessage("earth-exit", "*");
  });
}
const soundtrack = new Audio(
  URL.createObjectURL(
    await (await fetch(isLesson ? "media/score.m4a" : "media/film.m4a")).blob(),
  ),
);
soundtrack.loop = isLesson;
const timeline = isLesson ? new LessonClock() : soundtrack;
const ctx = ink.getContext("2d");
if (isLesson) {
  // Start from a user gesture, including a direct visit to a chapter.
  const startMusic = () => {
    if (soundtrack.paused) soundtrack.play().catch(() => {});
  };
  document.addEventListener("click", (e) => {
    if (e.target.closest("#chapters,#examples,#ink,#explore,#seek"))
      startMusic();
  });
  ink.addEventListener("pointerdown", startMusic);
  seek.addEventListener("input", startMusic);
  timeline.addEventListener("play", startMusic);
}
const rad = Math.PI / 180,
  cities = [
    [30.0444, 31.2357],
    [35.68, 139.69],
    [51.507, -0.128],
    [40.713, -74.006],
  ];
const clamp = (x) => Math.min(1, Math.max(0, x)),
  smooth = (x) => clamp(x) ** 2 * (3 - 2 * clamp(x));
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
function basis(lat, lon) {
  const x = Math.cos(lon * rad),
    y = Math.sin(lon * rad),
    z = Math.sin(lat * rad),
    w = Math.cos(lat * rad);
  return [
    [w * x, w * y, z],
    [-y, x, 0],
    [-z * x, -z * y, w],
  ];
}
function curve(order) {
  const side = 2 ** order;
  return Array.from({ length: 6 * side * side }, (_, id) => {
    const f = id >> (2 * order);
    let o = f & 1,
      i = 0,
      j = 0;
    for (let k = order - 1; k >= 0; k--) {
      const q = (id >> (2 * k)) & 3,
        v = [
          [0, 1, 3, 2],
          [0, 2, 3, 1],
          [3, 2, 0, 1],
          [3, 1, 0, 2],
        ][o][q];
      i = i * 2 + (v >> 1);
      j = j * 2 + (v & 1);
      o ^= [1, 0, 0, 3][q];
    }
    const uv = (n) => Math.tan((((2 * n + 1) / side - 1) * Math.PI) / 4),
      u = uv(i),
      v = uv(j);
    return [
      [1, u, v],
      [-u, 1, v],
      [-u, -v, 1],
      [-1, -v, -u],
      [v, -1, -u],
      [v, u, -1],
    ][f].map((x) => x / Math.hypot(1, u, v));
  });
}
let overview = [];
async function loadOverview() {
  const response = await fetch("media/overview.bin");
  if (!response.ok) return;
  const data = new Float32Array(await response.arrayBuffer());
  overview = Array.from({ length: data.length / 3 }, (_, i) =>
    data.subarray(i * 3, i * 3 + 3),
  );
}
const paths = [0, 1, 2, 3, 4, 5].map(curve);
const refinementTimes = [0, 1, 2, 4, 8, 12];
const duration = 0.42;
const orderAt = (time) =>
  refinementTimes.findLastIndex((start) => time >= start);
const snap = (x) => 1 - 2 ** (-10 * clamp(x)) * (1 - clamp(x));

// Sample the old path at the centres of the four new cells per parent.
// As in film.mm, normalize only after blending the 3D chord with its target.
const sources = paths.map((fine, order) => {
  if (!order) return null;
  const coarse = paths[order - 1];
  return fine.map((_, i) => {
    const x = (i + 0.5) / 4 - 0.5;
    const a = Math.max(0, Math.floor(x)),
      b = Math.min(coarse.length - 1, a + 1);
    const f = clamp(x - a);
    return coarse[a].map((v, j) => v * (1 - f) + coarse[b][j] * f);
  });
});
function deform(a, b, g) {
  const x = a[0] + (b[0] - a[0]) * g,
    y = a[1] + (b[1] - a[1]) * g,
    z = a[2] + (b[2] - a[2]) * g;
  const r = Math.hypot(x, y, z);
  return [x / r, y / r, z / r];
}
let comparison = null;
export function compareOrders(from, to) {
  if (
    reducedMotion.matches ||
    from < 2 ||
    from >= 16 ||
    orderAt(from) === orderAt(to)
  )
    return;
  comparison = { from, to, start: performance.now() };
}
function curveState(time, now) {
  if (!started) return { order: 4, g: 1, run: 1 };
  if (comparison) {
    const { from, to, start } = comparison;
    const a = orderAt(from),
      b = orderAt(to),
      direction = Math.sign(b - a);
    const steps = (now - start) / (duration * 1000);
    if (time === to && timeline.paused && steps < Math.abs(b - a)) {
      const current = a + direction * Math.floor(steps);
      const g = snap(steps % 1);
      return {
        orbit: from + (to - from) * smooth(steps / Math.abs(b - a)),
        order: direction > 0 ? current + 1 : current,
        g: direction > 0 ? g : 1 - g,
        run: 1,
      };
    }
    comparison = null;
  }
  const order = Math.max(1, orderAt(time));
  const x = clamp((time - 1) / 0.95);
  return {
    order,
    g: snap((time - refinementTimes[order]) / duration),
    run: x * x * x * (x * (6 * x - 15) + 10),
  };
}
let t = 0,
  manual = false,
  lat = 24,
  lon = 2,
  d = 4.4,
  query,
  request = 0,
  drag,
  started = false;
async function search(y, x) {
  const id = ++request;
  query = null;
  try {
    const res = await fetch("/near?lat=" + y + "&lon=" + x);
    if (!res.ok) throw Error("Query failed");
    const data = await res.json();
    if (id === request) {
      query = { ...data, point: basis(y, x)[0] };
      if (manual && d < 1.01) {
        const [, a, b, c] = data.hits[9];
        const [u, v, z] = query.point;
        d =
          1 +
          Math.max(
            0.0006,
            Math.min(0.8, Math.hypot(a - u, b - v, c - z) * 5.2),
          );
      }
    }
  } catch (e) {
    if (id === request) query = { error: true };
  }
}
function destination() {
  return cities[city.selectedIndex];
}
async function setup() {
  const adapter = await navigator.gpu?.requestAdapter();
  if (!adapter) throw Error("Open in a WebGPU-enabled browser");
  const gpu = await adapter.requestDevice(),
    context = earth.getContext("webgpu"),
    format = navigator.gpu.getPreferredCanvasFormat();
  context.configure({ device: gpu, format });
  const module = gpu.createShaderModule({
    code: await (await fetch("earth.wgsl")).text(),
  });
  const pipeline = await gpu.createRenderPipelineAsync({
    layout: "auto",
    vertex: { module, entryPoint: "vs" },
    fragment: { module, entryPoint: "fs", targets: [{ format }] },
  });
  const buffer = gpu.createBuffer({
    size: 144,
    usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST,
  });
  const views = await Promise.all(
    ["day", "night", "s2_a", "s2_b", "s2_c"].map(async (name) => {
      const img = await createImageBitmap(
        await (await fetch("media/" + name + ".jpg")).blob(),
      );
      const size = [img.width, img.height];
      const tex = gpu.createTexture({
        size,
        format: "rgba8unorm",
        usage:
          GPUTextureUsage.TEXTURE_BINDING |
          GPUTextureUsage.COPY_DST |
          GPUTextureUsage.RENDER_ATTACHMENT,
      });
      gpu.queue.copyExternalImageToTexture(
        { source: img },
        { texture: tex },
        size,
      );
      img.close();
      return tex.createView();
    }),
  );
  tiles = imagery(gpu);
  tiles.request(...destination(), false);
  const resources = [
    { buffer },
    gpu.createSampler({
      magFilter: "linear",
      minFilter: "linear",
      addressModeU: "repeat",
    }),
    ...views,
    ...tiles.views,
  ];
  const group = gpu.createBindGroup({
    layout: pipeline.getBindGroupLayout(0),
    entries: resources.map((resource, binding) => ({ resource, binding })),
  });
  return (values) => {
    gpu.queue.writeBuffer(
      buffer,
      0,
      new Float32Array([...values, ...tiles.values()]),
    );
    const cmd = gpu.createCommandEncoder(),
      pass = cmd.beginRenderPass({
        colorAttachments: [
          {
            view: context.getCurrentTexture().createView(),
            loadOp: "clear",
            storeOp: "store",
          },
        ],
      });
    pass.setPipeline(pipeline);
    pass.setBindGroup(0, group);
    pass.draw(3);
    pass.end();
    gpu.queue.submit([cmd.finish()]);
  };
}
let render, lastFrame;
const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
let heldSince = null,
  drift = 0,
  previousFrame = performance.now();
function frame() {
  const holding =
    isLesson && started && !manual && timeline.paused && !reducedMotion.matches;
  const now = performance.now();
  const elapsed = (now - previousFrame) / 1000;
  previousFrame = now;
  heldSince = holding ? (heldSince ?? now) : null;
  const loop = holding ? Math.floor((now - heldSince) * 0.03) / 30 : null;
  if (!manual && started) t = Math.min(timeline.currentTime, 74);
  if (timeline.ended && !manual && started) {
    if (isLesson) timeline.pause();
    manual = true;
    t = 74;
    lat = 18;
    lon = destination()[1] + 42;
    d = 5.6;
    play.textContent = "↻ Replay";
  }
  const key = [
    comparison ? now : 0,
    loop,
    innerWidth,
    innerHeight,
    devicePixelRatio,
    manual,
    lat,
    lon,
    d,
    t,
    started,
    request,
    !!query,
    document.body.classList.contains("studying"),
    overview.length,
    tiles.tick(),
    city.selectedIndex,
  ].join(",");
  if (key === lastFrame) {
    requestAnimationFrame(frame);
    return;
  }
  lastFrame = key;
  const w = innerWidth,
    h = innerHeight,
    scale = Math.min(devicePixelRatio, 1920 / w, 1400 / h);
  for (const canvas of [earth, ink])
    if (
      canvas.width !== Math.round(w * scale) ||
      canvas.height !== Math.round(h * scale)
    ) {
      canvas.width = Math.round(w * scale);
      canvas.height = Math.round(h * scale);
    }
  ctx.setTransform(scale, 0, 0, scale, 0, 0);
  ctx.clearRect(0, 0, w, h);
  const [y, x] = destination();
  const k = 0.62 * Math.max(1, (0.89 * h) / w);
  const span = (rows) =>
    Math.max(
      0.0002,
      ...rows.map(([, a, b, c]) =>
        Math.hypot(a - query.point[0], b - query.point[1], c - query.point[2]),
      ),
    );
  const fit = (rows) =>
    Math.min(0.8, span(rows) / (k * 0.29 * Math.min(1, w / h)));
  const near = query?.hits ? fit(query.hits) : 0.003;
  const full = query?.hits ? fit(query.leaves.flat()) : 0.008;
  const atlas = query?.atlas?.length ? fit(query.atlas) : full;
  const zoom = smooth((t - 16) / 7.95);
  const aim = smooth((t - 16) / 4.15);
  const mix = (a, b, f) => a + (b - a) * f;
  const travel = (a, b, f) => Math.exp(mix(Math.log(a), Math.log(b), f));
  const refinement = !manual && t < 18 ? curveState(t, now) : null;
  let shift = 0;
  if (!manual) {
    const orbit = refinement?.orbit ?? Math.min(t, 16);
    lat = mix(24 - 5 * Math.sin(orbit * 0.18), y, aim);
    lon = 2 + orbit * 4.5 + (((x - 74 + 540) % 360) - 180) * aim;
    shift = Math.min(0.215, (w / h) * (w < h ? 0.04 : 0.13));
    let altitude = travel(3.4, full * 1.45, zoom);
    if (t >= 24) altitude = travel(full * 1.45, full, smooth((t - 24) / 12));
    if (t >= 36) altitude = travel(full, near, smooth((t - 36) / 6));
    if (t >= 44 && t < 52) {
      lat = 17;
      lon = x - 28 + (t - 44) * 5;
      altitude = 3.5 + 0.22 * Math.sin((t - 44) * 0.4);
    }
    if (t >= 52 && t < 68)
      altitude = travel(atlas * 1.1, near, smooth((t - 59) / 4));
    if (t >= 68) {
      const out = smooth((t - 68) / 4.5);
      altitude = travel(near, 4.6, out);
      shift *= 1 - out;
      lon = x + 42 * smooth((t - 71) / 3);
      lat = mix(y, 18, smooth((t - 71) / 3));
    }
    // A slow orbit only in the wide shots. Close-up targets stay under the pointer.
    const wide = t < 22 || (t >= 44 && t < 52) || t >= 70;
    if (!wide || reducedMotion.matches) drift = 0;
    else if (loop !== null) drift = 1.25 * Math.sin((loop * Math.PI) / 6);
    else drift *= Math.exp(-elapsed * 6);
    lon += Math.min(1, altitude / 2) * drift;
    d = 1 + altitude;
  }
  if (manual && d < 1.15) tiles.request(lat, lon, true);
  const [front, right, up] = basis(lat, lon);
  sceneShift = shift;
  render([
    ...front,
    d,
    ...right,
    k,
    ...up,
    0,
    earth.width,
    earth.height,
    shift,
    0,
  ]);
  const project = (p) => {
    const z = dot(p, front);
    if (z < 1 / d) return null;
    const s = h / (k * (d - z));
    return [w / 2 + h * shift + dot(p, right) * s, h / 2 - dot(p, up) * s];
  };
  if (!manual && t < 18) {
    const { order, g, run } = refinement;
    const points = paths[order],
      source = sources[order];
    const fade = 1 - smooth(((refinement.orbit ?? t) - 15) / 3);
    const end = Math.min(points.length, Math.floor(points.length * run) + 1);
    let closest = null;
    const visible = [];
    ctx.beginPath();
    let previous = null,
      head = null;
    const subdivisions = Math.max(1, 12 >> order);
    for (let i = 0; i < end; i++) {
      const v = g === 1 ? points[i] : deform(source[i], points[i], g);
      // Follow the surface between widely spaced points at the coarsest levels.
      for (let j = 1; j < subdivisions && previous; j++) {
        const mid = project(deform(previous, v, j / subdivisions));
        if (mid) ctx[head ? "lineTo" : "moveTo"](...mid);
        head = mid;
      }
      const p = project(v);
      if (p && loop !== null) visible.push({ p, i });
      if (p && inspection && timeline.paused) {
        const distance = Math.hypot(inspection[0] - p[0], inspection[1] - p[1]);
        if (!closest || distance < closest.distance)
          closest = { p, distance, i };
      }
      if (p) ctx[head ? "lineTo" : "moveTo"](...p);
      head = p;
      previous = v;
    }
    ctx.globalAlpha = fade;
    ctx.lineJoin = "round";
    ctx.lineCap = "round";
    const widths = [4.4, 3.8, 3.2, 2.6, 2.1, 1.6];
    const width = Math.max(
      1.1,
      (widths[order - 1] * (1 - g) + widths[order] * g) * Math.min(1, h / 900),
    );
    for (const [weight, color] of [
      [width + 5, "#ff840020"],
      [width + 1.6, "#ff9a3366"],
      [width, "#ffca70"],
    ]) {
      ctx.strokeStyle = color;
      ctx.lineWidth = weight;
      ctx.stroke();
    }
    if (head && run > 0 && run < 1) {
      ctx.beginPath();
      ctx.arc(...head, 4, 0, Math.PI * 2);
      ctx.fillStyle = "#fff9da";
      ctx.fill();
    }
    if (visible.length > 1) {
      // Travel along consecutive visible edges without connecting hidden cells.
      const pos = (loop * Math.min(22, visible.length / 5)) % visible.length;
      const j = Math.floor(pos),
        a = visible[j],
        b = visible[j + 1];
      if (b && b.i === a.i + 1) {
        const p = a.p.map((v, i) => v + (b.p[i] - v) * (pos - j));
        ctx.save();
        ctx.shadowBlur = 13;
        ctx.shadowColor = "#ffab38";
        ctx.fillStyle = "#fff9d5";
        ctx.beginPath();
        ctx.arc(...p, 3.5, 0, Math.PI * 2);
        ctx.fill();
        ctx.restore();
      }
    }
    ctx.globalAlpha = 1;
    if (closest && closest.distance < 90) {
      const {
        p: [x, y],
        i,
      } = closest;
      ctx.save();
      ctx.fillStyle = "#fff5db";
      ctx.beginPath();
      ctx.arc(x, y, 5, 0, Math.PI * 2);
      ctx.fill();
      const text =
        "CELL " +
        (i + 1) +
        " / " +
        points.length +
        (order > 1 ? "   PARENT " + (1 + (i >> 2)) : "");
      ctx.font = "12px Menlo, monospace";
      const width = ctx.measureText(text).width + 20;
      const left = Math.max(8, Math.min(w - width - 8, x - width / 2)),
        top = Math.max(50, y - 44);
      ctx.fillStyle = "#060a14eb";
      ctx.fillRect(left, top, width, 28);
      ctx.fillStyle = "#ffca70";
      ctx.fillText(text, left + 10, top + 18);
      ctx.restore();
    }
  }
  if (!manual && ((t > 15 && t < 22) || (t > 70 && t < 74))) {
    ctx.globalAlpha =
      t < 22
        ? smooth((t - 15) / 1.3) * (1 - smooth((t - 20) / 2))
        : smooth((t - 70) / 2);
    ctx.fillStyle = "#ffcb7cbb";
    for (const p of overview) {
      const pt = project(p);
      if (pt && pt[0] >= 0 && pt[0] < w && pt[1] >= 0 && pt[1] < h)
        ctx.fillRect(pt[0], pt[1], 1.35, 1.35);
    }
    ctx.globalAlpha = 1;
  }
  drawScene(ctx, {
    loop,
    t,
    q: query,
    w,
    h,
    project,
    manual,
    cx: w / 2 + h * shift,
    cy: h / 2,
    radius: h / (k * Math.sqrt(d * d - 1)),
  });
  const [a, b, opacity] = script(
    t,
    city.selectedIndex === 4 ? "your area" : city.value,
    query,
  );
  const copy = manual
    ? [
        query?.error
          ? "Search unavailable"
          : query
            ? "10 nearest · " + query.read + " points measured"
            : "Searching…",
        "Drag to orbit · pinch or scroll to zoom · tap to search",
      ]
    : started
      ? [a, b]
      : ["Ten out of", "a million."];
  title.textContent = copy[0];
  sub.textContent = copy[1];
  const chapter = chapters.findLastIndex(([start]) => start <= t);
  label.textContent = manual
    ? "EXPLORE"
    : started
      ? "0" + (chapter + 1) + "  /  " + chapters[chapter][1].toUpperCase()
      : "A LIVE FILM   /   01:14";
  document.body.classList.toggle("cover", !started && !manual);
  document.body.classList.toggle("end", !manual && t >= 70.45);
  document.body.classList.toggle("manual", manual);
  title.parentElement.style.opacity = manual || !started ? 1 : opacity;
  title.parentElement.style.transform =
    "translateY(" + (manual || !started ? 0 : 12 * (1 - opacity)) + "px)";
  seek.style.setProperty("--progress", (t / 74) * 100 + "%");
  seek.value = t;
  clock.textContent = String(Math.floor(t)).padStart(2, "0") + " / 74";
  requestAnimationFrame(frame);
}
function interactive() {
  timeline.pause();
  manual = true;
  play.textContent = "↻ Replay";
}
play.onclick = async () => {
  fingers.clear();
  drag = null;
  if (!timeline.paused) {
    timeline.pause();
    play.textContent = "▶ Resume";
    return;
  }
  if (manual || timeline.ended || timeline.currentTime >= 74) {
    timeline.currentTime = 0;
    tiles.request(...destination(), false);
    search(...destination());
  }
  manual = false;
  started = true;
  await timeline.play();
  play.textContent = "Ⅱ Pause";
};
seek.oninput = () => {
  comparison = null;
  fingers.clear();
  drag = null;
  if (manual) {
    search(...destination());
    tiles.request(...destination(), false);
  }
  manual = false;
  started = true;
  timeline.currentTime = Number(seek.value);
  if (timeline.paused) play.textContent = "▶ Resume";
};
let previousCity = 0;
city.onchange = async () => {
  if (city.selectedIndex === 4) {
    city.selectedIndex = previousCity;
    city.disabled = true;
    try {
      const { coords } = await new Promise((resolve, reject) =>
        navigator.geolocation.getCurrentPosition(resolve, reject, {
          enableHighAccuracy: false,
          timeout: 9000,
        }),
      );
      cities[4] = [coords.latitude, coords.longitude].map(
        (x) => Math.round(x * 10) / 10,
      );
      city.selectedIndex = 4;
    } catch {
      $("notice").textContent = "Location unavailable. Choose a city instead.";
      setTimeout(() => ($("notice").textContent = ""), 5000);
      return;
    } finally {
      city.disabled = false;
    }
  }
  previousCity = city.selectedIndex;
  tiles?.request(...destination(), false);
  [lat, lon] = destination();
  search(lat, lon);
  if (manual) d = 1.003;
};
explore.onclick = () => {
  interactive();
  search(...destination());
  [lat, lon] = destination();
  d = 1.003;
};
const fingers = new Map();
let pinch;
function gap() {
  const [a, b] = fingers.values();
  return Math.max(1, Math.hypot(a[0] - b[0], a[1] - b[1]));
}
ink.onpointerdown = (e) => {
  if (manual) {
    ink.setPointerCapture(e.pointerId);
    fingers.set(e.pointerId, [e.clientX, e.clientY]);
    if (fingers.size > 1) {
      drag = null;
      pinch = [gap(), d];
      return;
    }
    drag = [e.clientX, e.clientY, lat, lon];
  }
};
ink.onpointermove = (e) => {
  if (!manual || !fingers.has(e.pointerId)) return;
  fingers.set(e.pointerId, [e.clientX, e.clientY]);
  if (fingers.size > 1) {
    d = 1 + Math.max(0.0006, Math.min(6, ((pinch[1] - 1) * pinch[0]) / gap()));
    return;
  }
  if (!drag) return;
  const factor =
    ((d - 1) * Math.max(1, (0.89 * innerHeight) / innerWidth) * 0.62) /
    rad /
    innerHeight;
  lat = Math.max(
    -89.99,
    Math.min(89.99, drag[2] + (e.clientY - drag[1]) * factor),
  );
  lon =
    drag[3] -
    ((e.clientX - drag[0]) * factor) / Math.max(0.05, Math.cos(lat * rad));
};
ink.onpointercancel = () => {
  drag = null;
  fingers.clear();
};
ink.onpointerup = (e) => {
  fingers.delete(e.pointerId);
  if (!manual) return;
  if (!drag) return;
  const tap = Math.hypot(e.clientX - drag[0], e.clientY - drag[1]) < 5;
  drag = null;
  if (!tap) return;
  pickPoint(e.clientX, e.clientY, 0);
};
function pickPoint(x, y, shift) {
  const [f, r, u] = basis(lat, lon),
    scale =
      (0.62 * Math.max(1, (0.89 * innerHeight) / innerWidth)) / innerHeight;
  const a = (x - innerWidth / 2 - shift * innerHeight) * scale,
    b = (innerHeight / 2 - y) * scale;
  const m = a * a + b * b,
    disc = 1 - m * (d * d - 1);
  if (disc < 0) return;
  const z = (d * d - 1) / (d + Math.sqrt(disc));
  const p = f.map((v, i) => v * (d - z) + z * (a * r[i] + b * u[i]));
  search(Math.asin(p[2]) / rad, Math.atan2(p[1], p[0]) / rad);
}
ink.onwheel = (e) => {
  if (manual)
    d = 1 + Math.max(0.0006, Math.min(6, (d - 1) * Math.exp(e.deltaY * 0.003)));
};
sub.onclick = () => {
  if (t >= 70.45 && !manual) explore.click();
};
$("mute").onclick = () => {
  soundtrack.muted = !soundtrack.muted;
  $("mute").textContent = soundtrack.muted ? "Unmute" : "Mute";
};
$("full").onclick = () =>
  document.fullscreenElement
    ? document.exitFullscreen()
    : document.documentElement.requestFullscreen();
document.addEventListener("keydown", (e) => {
  if (e.target.matches("select,input,button")) return;
  if (e.code === "Space") {
    e.preventDefault();
    play.click();
  }
  if (e.key === "ArrowRight" || e.key === "ArrowLeft") {
    seek.value = t + (e.key === "ArrowRight" ? 5 : -5);
    seek.oninput();
  }
});
search(...destination()).then(loadOverview);
setup()
  .then((draw) => {
    render = draw;
    play.disabled = false;
    frame();
    if (embedded) {
      if (params.get("sound") !== "true") $("mute").click();
      play.click();
    }
  })
  .catch((e) => {
    sub.textContent = e.message;
    console.error(e);
  })
  .finally(() => {
    if (embedded) parent.postMessage("earth-ready", "*");
  });
export { timeline };
