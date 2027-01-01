import {
  compareOrders,
  timeline,
  inspectCell,
  pickOrigin,
  restoreOrigin,
} from "./live.js";
import { chapters } from "./scenes.js";

// Each example is a keyframe on the visual timeline, independent of the music.
const lessons = [
  [
    "Hilbert curve",
    "Each subdivision replaces one cell with four. Point at a turn to see its cell and parent.",
    [
      [3.55, "96 cells"],
      [7.55, "384"],
      [11.55, "1,536"],
      [15.35, "6,144"],
    ],
  ],
  [
    "Ten nearest",
    "Choose a destination. At Search origin, tap the map to find the ten nearest simulated places.",
    [
      [17, "Earth"],
      [20, "Region"],
      [23.7, "Search origin"],
    ],
  ],
  [
    "Box tree",
    "Tap a new origin. A box beyond the tenth result can be skipped.",
    [
      [27, "Boxes"],
      [29.7, "Lower bounds"],
      [36.5, "Leaves"],
      [42, "Cutoff radius"],
    ],
  ],
  [
    "Distance",
    "Compare both routes. On a sphere, the shorter straight chord also has the shorter surface arc.",
    [
      [47.25, "Chords"],
      [50.85, "Surface arcs"],
    ],
  ],
  [
    "Atlas",
    "An atlas can store a shortlist for a whole cell. If none exists, the tree finds the same ten.",
    [
      [54.5, "Cell"],
      [58, "Candidates"],
      [63.5, "Ranks 9–10"],
      [66.5, "Full precision"],
    ],
  ],
  [
    "Verification",
    "Every search checks the ten IDs against a full scan. Choose Explore to test a different point.",
    [
      [68.55, "Ten results"],
      [70, "Pull back"],
      [73, "Planet"],
    ],
  ],
];
const $ = (id) => document.getElementById(id);
const nav = $("chapters"),
  menu = $("contents"),
  seek = $("seek"),
  play = $("play"),
  ink = $("ink"),
  panel = $("lesson"),
  hold = $("hold");
let scene = -1,
  auto = false,
  deadline = 0,
  drag = null,
  initial = false;
const idleMs = 4500;
const manual = () => document.body.classList.contains("manual");
const current = () =>
  Math.max(
    0,
    chapters.findLastIndex(([s]) => timeline.currentTime >= s),
  );
const start = (i) => chapters[i][0];
const end = (i) => chapters[i + 1]?.[0] ?? 74;
function seekTo(time) {
  seek.value = time;
  seek.dispatchEvent(new Event("input"));
}
function showMenu(open) {
  menu.setAttribute("aria-expanded", String(open));
}
menu.onclick = () => {
  const opening = menu.getAttribute("aria-expanded") !== "true";
  if (opening && !timeline.paused) pauseStudy();
  showMenu(opening);
};
document.addEventListener("pointerdown", (e) => {
  if (!e.target.closest("header")) showMenu(false);
});
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") showMenu(false);
});
function pauseStudy(sticky = false) {
  if (play.disabled) return;
  if (!timeline.paused) {
    timeline.pause();
    auto = true;
  }
  if (sticky) auto = false;
  deadline = performance.now() + idleMs;
  initial = true;
  play.textContent = "▶ Resume";
}
function jump(i) {
  restoreOrigin();
  pauseStudy(true);
  seekTo(lessons[i][2][0][0]);
  showMenu(false);
}
const buttons = lessons.map(([name], i) => {
  const b = document.createElement("button");
  b.textContent = name;
  b.dataset.number = String(i + 1).padStart(2, "0");
  b.title = "Pause at " + name;
  b.onclick = () => jump(i);
  nav.append(b);
  return b;
});
hold.onclick = () => {
  auto = false;
};
function updateScene(i) {
  scene = i;
  menu.textContent = "Scenes · " + lessons[i][0];
  for (const [index, b] of buttons.entries()) {
    if (i === index) b.setAttribute("aria-current", "step");
    else b.removeAttribute("aria-current");
  }
  $("prompt").textContent = lessons[i][1];
  $("examples").replaceChildren(
    ...lessons[i][2].map(([time, name]) => {
      const b = document.createElement("button");
      b.textContent = name;
      b.onclick = () => {
        pauseStudy();
        const from = timeline.currentTime;
        seekTo(time);
        if (i === 0) compareOrders(from, time);
      };
      return b;
    }),
  );
}
function update() {
  for (const button of buttons)
    if (button.disabled !== play.disabled) button.disabled = play.disabled;
  const i = current(),
    t = timeline.currentTime;
  if (i !== scene) updateScene(i);
  const fraction = (t - start(i)) / (end(i) - start(i));
  buttons[i].style.setProperty("--through", (fraction * 100).toFixed(1) + "%");
  const studying = initial && timeline.paused && !manual() && !timeline.ended;
  panel.hidden = !studying;
  document.body.classList.toggle("studying", studying);
  if (!studying) return;
  const remain = deadline - performance.now();
  if (auto && remain <= 0 && !drag && !document.hidden && !$("city").disabled) {
    auto = false;
    showMenu(false);
    play.click();
    return;
  }
  const index = lessons[i][2].reduce(
    (best, [time], j, rows) =>
      Math.abs(time - t) < Math.abs(rows[best][0] - t) ? j : best,
    0,
  );
  Array.from($("examples").children).forEach((el, j) =>
    el.setAttribute("aria-pressed", String(index === j)),
  );
  hold.hidden = !auto;
  const status = auto
    ? drag
      ? "Exploring"
      : "Resumes in " + Math.max(1, Math.ceil(remain / 1000)) + "s"
    : "Paused";
  if ($("status").textContent !== status) $("status").textContent = status;
}
timeline.addEventListener("play", () => {
  restoreOrigin();
  initial = true;
  auto = false;
});
$("explore").addEventListener("click", () => {
  auto = false;
  drag = null;
});
seek.addEventListener("input", (e) => {
  if (e.isTrusted && !timeline.paused) pauseStudy();
  wake();
  initial = true;
});
play.addEventListener("click", () => {
  auto = false;
});
$("city").addEventListener("pointerdown", () => {
  if (!manual() && !timeline.paused) pauseStudy();
});
$("city").addEventListener("change", () => {
  deadline = performance.now() + idleMs;
});
function wake() {
  if (auto) deadline = performance.now() + idleMs;
}
document.addEventListener("pointermove", wake);
document.addEventListener("keydown", wake);
document.addEventListener("visibilitychange", wake);
ink.addEventListener("pointerdown", (e) => {
  if (manual() || play.disabled || !e.isPrimary) return;
  if (!initial) seekTo(lessons[0][2][0][0]);
  pauseStudy();
  const i = current();
  drag = { i, x: e.clientX, y: e.clientY, t: timeline.currentTime };
  ink.setPointerCapture(e.pointerId);
});
ink.addEventListener("pointermove", (e) => {
  if (current() === 0 && initial && timeline.paused && !manual())
    inspectCell(e.clientX, e.clientY);
  if (!drag || !e.isPrimary) return;
  const { i, x, t } = drag;
  const target = t + ((e.clientX - x) / innerWidth) * (end(i) - start(i)) * 1.5;
  seekTo(Math.max(start(i) + 0.05, Math.min(end(i) - 0.05, target)));
});
ink.addEventListener("pointerup", (e) => {
  if (!drag || Math.hypot(e.clientX - drag.x, e.clientY - drag.y) > 5) return;
  if (current() === 0) inspectCell(e.clientX, e.clientY);
  else if (current() === 1 || current() === 2) pickOrigin(e.clientX, e.clientY);
});
ink.addEventListener("lostpointercapture", () => {
  drag = null;
  wake();
});
ink.addEventListener(
  "wheel",
  (e) => {
    if (manual() || play.disabled) return;
    e.preventDefault();
    const i = current();
    pauseStudy();
    seekTo(
      Math.max(
        start(i) + 0.1,
        Math.min(end(i) - 0.05, timeline.currentTime + e.deltaY * 0.008),
      ),
    );
  },
  { passive: false },
);
update();
setInterval(update, 100);
