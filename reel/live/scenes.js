const clamp = (x) => Math.max(0, Math.min(1, x));
const ease = (x) => clamp(x) ** 2 * (3 - 2 * clamp(x));
const amber = "#ffc064",
  ice = "#8fddff",
  bone = "#fff5db";
export const chapters = [
  [0, "Hilbert"],
  [16, "Descent"],
  [24, "Box tree"],
  [44, "Distance"],
  [52, "Atlas"],
  [68, "Return"],
];
export function script(t, city, q) {
  const count = q?.read,
    n = q?.leaves?.length,
    slots = q?.atlas?.length;
  const cues = [
    [0, "How do you fit a planet into memory?", "Start with a Hilbert curve."],
    [4, "Each turn visits a new cell.", "Subdivide and repeat."],
    [8, "One path crosses six cube faces.", "Every cell gets an address."],
    [12, "6,144 cells.", "One continuous line."],
    [16, "Descend into " + city + ".", "Find the ten nearest places."],
    [20, "A million simulated locations,", "weighted by city lights."],
    [24, "Which regions can we rule out?", "Group nearby points into boxes."],
    [28, "The closest edge sets a limit.", "Nothing inside can be nearer."],
    [
      31,
      "Open the nearest boxes first.",
      "Follow the tree down to its leaves.",
    ],
    [35, "At the leaves,", "measure the individual points."],
    [37, "Found ten?", "Keep the tenth distance."],
    [
      39.6,
      "Skip boxes beyond that radius.",
      count ? count + " points measured in " + n + " leaves." : "",
    ],
    [44, "How do we rank the points?", "Compare chords through Earth."],
    [48, "On a sphere, shorter chords", "always mean shorter arcs."],
    [52, "What if we did the work earlier?", "Build an atlas of shortlists."],
    [
      56.5,
      slots ? "One cell, one shortlist." : "No shortlist for this cell.",
      slots ? slots + " slots for nearby candidates." : "The tree takes over.",
    ],
    [
      59,
      slots ? "Twelve slots per cache line." : "The same exact search.",
      slots ? "Compare four at a time." : "Only open promising boxes.",
    ],
    [62, "Ninth or tenth?", "Look closer at the distances."],
    [65, "Rank with the original coordinates.", "Break ties by the lower ID."],
    [
      68,
      q?.hits ? "The same ten as a full scan." : "Ten out of a million.",
      "",
    ],
    [70.45, "GeoTrie2", "Explore the planet ↗"],
  ];
  const i = cues.findLastIndex((c) => c[0] <= t),
    [start, a, b] = cues[i];
  return [
    a,
    b,
    Math.min(
      ease((t - start) / 0.38),
      ease(((cues[i + 1]?.[0] ?? 75) - t) / 0.23),
    ),
  ];
}
export function drawScene(
  ctx,
  { t, q, w, h, project, manual, cx, cy, radius, loop = null },
) {
  const unit = Math.min(w, h),
    small = w < 700;
  function line(points, color, width = 1, dash = []) {
    ctx.beginPath();
    points.forEach(([x, y], i) => ctx[i ? "lineTo" : "moveTo"](x, y));
    ctx.strokeStyle = color;
    ctx.lineWidth = width;
    ctx.setLineDash(dash);
    ctx.stroke();
    ctx.setLineDash([]);
  }
  function mark(p, r, color) {
    ctx.beginPath();
    ctx.arc(...p, r, 0, Math.PI * 2);
    ctx.fillStyle = color;
    ctx.fill();
  }
  function text(str, x, y, color = bone, size = 12) {
    ctx.fillStyle = color;
    ctx.font = "500 " + size + "px ui-monospace,Menlo,monospace";
    ctx.fillText(str, x, y);
  }
  const pulse = (phase) => 0.5 - 0.5 * Math.cos(phase * Math.PI * 2);
  function beacon(p, color, phase) {
    ctx.save();
    ctx.globalAlpha *= 0.8 * (1 - phase);
    ctx.strokeStyle = color;
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    ctx.arc(...p, 5 + phase * 14, 0, Math.PI * 2);
    ctx.stroke();
    ctx.restore();
  }
  ctx.save();
  if (!manual && t >= 44 && t < 52) {
    const a = 2.78;
    for (let i = 0; i < 2; i++) {
      const angle = i ? 1.36 : 2.25,
        color = i ? ice : amber;
      const at = (k) => [
        cx + radius * Math.cos(a + k * angle),
        cy + radius * Math.sin(a + k * angle),
      ];
      const fraction = ease((t - 44 - i * 0.85) / 1.55);
      if (!fraction) continue;
      const p = at(0),
        end = at(1);
      line(
        [p, p.map((v, j) => v + (end[j] - v) * fraction)],
        color,
        2.5,
        [6, 4],
      );
      mark(p, 5, bone);
      if (fraction === 1) mark(end, 5, color);
      const arc = ease((t - 47.4 - i * 0.65) / 1.65);
      line(
        Array.from({ length: 90 }, (_, j) => at((j / 89) * arc)),
        color,
        4,
      );
      if (loop !== null) {
        const f = (loop / 4) % 1;
        ctx.globalAlpha = Math.sin(f * Math.PI);
        mark(
          p.map((v, j) => v + (end[j] - v) * f * fraction),
          3.8,
          bone,
        );
        if (arc > 0) mark(at(f * arc), 3.8, bone);
        ctx.globalAlpha = 1;
      }
    }
    ctx.restore();
    return;
  }
  if (!q?.hits || (!manual && (t < 18 || t >= 70.45))) {
    ctx.restore();
    return;
  }
  const origin = project(q.point);
  if (!origin) {
    ctx.restore();
    return;
  }
  const hits = q.hits.map(([id, ...v]) => ({
    id,
    p: project(v),
    meters:
      12742000 * Math.asin(Math.hypot(...v.map((a, i) => a - q.point[i])) / 2),
  }));
  const points = (rows) =>
    rows.map((row) => project(row.slice(1))).filter(Boolean);
  const tree = !manual && t >= 24 && t < 44;
  const atlas = !manual && t >= 52 && t < 62;
  if (tree || atlas) {
    const groups = atlas && q.atlas.length ? [q.atlas] : q.leaves;
    groups.forEach((rows, i) => {
      const ps = points(rows);
      if (!ps.length) return;
      const xs = ps.map((p) => p[0]),
        ys = ps.map((p) => p[1]);
      const x = Math.min(...xs) - 7,
        y = Math.min(...ys) - 7,
        b = Math.max(...xs) + 7,
        c = Math.max(...ys) + 7;
      const progress = atlas
        ? ease((t - 52) / 2)
        : ease((t - 24 - (i * 3) / groups.length) / 1.2);
      ctx.globalAlpha =
        progress * (tree && t > 37 ? 1 - 0.82 * ease((t - 37) / 2) : 1);
      const active =
        atlas ||
        i ===
          Math.min(
            groups.length - 1,
            Math.floor(clamp((t - 31) / 5) * groups.length),
          );
      ctx.fillStyle = active ? "#ffc06418" : "#82d8ff0a";
      ctx.fillRect(x, y, b - x, c - y);
      line(
        [
          [x, y],
          [b, y],
          [b, c],
          [x, c],
          [x, y],
        ],
        active ? amber : ice,
        active ? 1.8 : 1,
      );
      if (loop !== null && progress > 0) {
        // Sweep each projected leaf boundary without changing the search bounds.
        const phase = (loop / 5 + i / groups.length) % 1;
        const perimeter = 2 * (b - x + c - y);
        let distance = phase * perimeter;
        const corners = [
          [x, y],
          [b, y],
          [b, c],
          [x, c],
          [x, y],
        ];
        for (let j = 0; j < 4; j++) {
          const start = corners[j],
            end = corners[j + 1];
          const length = Math.hypot(end[0] - start[0], end[1] - start[1]);
          if (distance <= length) {
            mark(
              start.map((v, k) => v + ((end[k] - v) * distance) / length),
              3,
              bone,
            );
            break;
          }
          distance -= length;
        }
      }
      if (tree && t >= 28 && t < 31) {
        const closest = [
          Math.max(x, Math.min(b, origin[0])),
          Math.max(y, Math.min(c, origin[1])),
        ];
        line([origin, closest], bone, 1.6, [3, 4]);
        mark(closest, 3, bone);
      }
      ps.forEach((p, j) => {
        if (j / ps.length < progress)
          mark(p, active ? 3 : 2, active ? amber : ice);
      });
    });
    ctx.globalAlpha = 1;
    if (atlas && q.atlas.length && t >= 56.5) {
      const step = Math.min(15, w * 0.034),
        left = small ? w * 0.08 : w * 0.065,
        top = h * 0.24;
      text("ATLAS   /   " + q.atlas.length + " SLOTS", left, top, amber);
      const lane =
        Math.floor(loop === null ? (t - 59) * 5 : loop * 1.6) %
        Math.ceil(q.atlas.length / 4);
      q.atlas.forEach((row, i) => {
        const p = [
          left + (i % 12) * step,
          top + 24 + Math.floor(i / 12) * step,
        ];
        const active = (loop !== null || t >= 59) && Math.floor(i / 4) === lane;
        mark(p, step * 0.27, active ? amber : bone);
        const target = project(row.slice(1));
        if (active && target) line([p, target], "#ffbf6877");
      });
    }
  }
  const reveal =
    manual ||
    (t >= 22 && t < 24 && document.body.classList.contains("studying"))
      ? 1
      : t < 37
        ? 0
        : tree
          ? ease((t - 37) / 1.75)
          : t < 62
            ? 0
            : 1;
  if (reveal && hits[9].p) {
    const r = Math.hypot(hits[9].p[0] - origin[0], hits[9].p[1] - origin[1]);
    ctx.beginPath();
    ctx.arc(...origin, r * reveal, 0, Math.PI * 2);
    ctx.strokeStyle = "#ffc064aa";
    ctx.lineWidth = 1.5;
    ctx.stroke();
    hits.forEach(({ p }, i) => {
      if (!p || i >= reveal * 10) return;
      const focus = !manual && t >= 62 && t < 68 && i >= 8;
      const color = focus && i === 8 ? ice : amber;
      line([origin, p], focus ? color : "#ffcc7960", focus ? 2 : 1);
      mark(p, focus ? 8 : 5, "#17130f");
      mark(p, focus ? 6 : 3.5, color);
      if (loop !== null) {
        if (t >= 62 && t < 68) {
          if (focus) beacon(p, color, (loop / 3 + (i - 8) * 0.5) % 1);
        } else {
          const phase = (loop / 6 + 1 - i / 10) % 1;
          if (phase < 0.24) beacon(p, color, phase / 0.24);
        }
      }
    });
  }
  if (!manual && t >= 62 && t < 68) {
    for (let i = 8; i < 10; i++) {
      const x = w * 0.06,
        y = h * (0.25 + (i - 8) * 0.11);
      text(
        String(i + 1).padStart(2, "0") + "   /   ID " + hits[i].id,
        x,
        y,
        i === 8 ? ice : amber,
      );
      text(
        hits[i].meters.toFixed(t < 65 ? 0 : 3) + " m",
        x,
        y + 31,
        bone,
        small ? 18 : 25,
      );
    }
  }
  if (manual && !small && radius > h * 4) {
    hits.forEach(({ meters, id }, i) => {
      text(
        String(i + 1).padStart(2, "0") +
          "    " +
          String(id).padStart(6, "0") +
          "    " +
          meters.toFixed(1) +
          " m",
        w * 0.05,
        h * 0.2 + i * Math.min(23, h * 0.038),
        bone,
        12,
      );
    });
  }
  if (manual && hits[0]) {
    text(
      "NEAREST   " + hits[0].meters.toFixed(1) + " m",
      w * 0.05,
      h * 0.15,
      amber,
    );
  }
  ctx.shadowColor = amber;
  ctx.shadowBlur = 12;
  mark(origin, 6, bone);
  if (loop !== null) beacon(origin, amber, (loop / 2.8) % 1);
  ctx.beginPath();
  ctx.arc(
    ...origin,
    10 + 6 * (manual ? 0 : loop === null ? t % 1 : pulse(loop / 2.8)),
    0,
    Math.PI * 2,
  );
  ctx.strokeStyle = bone;
  ctx.stroke();
  ctx.restore();
}
