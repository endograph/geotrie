// Keep a bounded working set. Each surface has its own georeference so a
// late tile cannot drift with the camera or appear over the wrong city.
const wrap = (x) => ((((x + 180) % 360) + 360) % 360) - 180;
const mercator = (lat) => Math.asinh(Math.tan((lat * Math.PI) / 180)) / Math.PI;
async function bitmap(url, signal) {
  const response = await fetch(url, {
    signal,
    referrerPolicy: "no-referrer",
    cache: "force-cache",
  });
  if (!response.ok) throw Error(response.status + " " + url);
  return createImageBitmap(await response.blob());
}
async function mosaic(n, size, url, signal) {
  const canvas = new OffscreenCanvas(n * size, n * size),
    ctx = canvas.getContext("2d");
  let next = 0;
  async function worker() {
    while (next < n * n) {
      const i = next++,
        x = i % n,
        y = Math.floor(i / n);
      const img = await bitmap(url(x, y), signal);
      ctx.drawImage(img, x * size, y * size, size, size);
      img.close();
    }
  }
  await Promise.all(Array.from({ length: 4 }, worker));
  return canvas.transferToImageBitmap();
}
function nasa(lat, lon, signal) {
  const x = Math.floor((lon + 180) / 22.5) - 1,
    y = Math.min(5, Math.max(0, Math.floor((90 - lat) / 22.5) - 1));
  return {
    box: [wrap((x + 1.5) * 22.5 - 180), 90 - (y + 1.5) * 22.5, 67.5, 67.5],
    image: mosaic(
      3,
      1024,
      (i, j) => "media/earth-" + ((x + i + 16) % 16) + "-" + (y + j) + ".jpg",
      signal,
    ),
  };
}
function sentinel(lat, lon, span, size, signal) {
  const width = span / Math.cos((lat * Math.PI) / 180);
  const box = [
    lon - width / 2,
    lat - span / 2,
    lon + width / 2,
    lat + span / 2,
  ].map((v) => v.toFixed(6));
  const url =
    "https://tiles.maps.eox.at/map?service=WMS&request=GetMap&version=1.1.1&layers=s2cloudless&styles=&srs=EPSG:4326&bbox=" +
    box.join(",") +
    "&width=" +
    size +
    "&height=" +
    size +
    "&format=image/jpeg";
  const key = lat.toFixed(4) + "-" + lon.toFixed(4);
  const local = [
    "30.0444-31.2357",
    "35.6800-139.6900",
    "51.5070--0.1280",
    "40.7130--74.0060",
  ].includes(key);
  const image = local
    ? bitmap("media/map-" + key + "-" + size + ".jpg", signal).catch(() =>
        bitmap(url, signal),
      )
    : bitmap(url, signal);
  return { box: [lon, lat, width, span], image };
}
function aerial(lat, lon, signal) {
  const japan = Math.abs(lat - 35.68) < 0.2 && Math.abs(lon - 139.69) < 0.2;
  const nyc = Math.abs(lat - 40.713) < 0.08 && Math.abs(lon + 74) < 0.08;
  if (!japan && !nyc) return null;
  const z = 15,
    side = 2 ** z,
    n = 6;
  const x = Math.round(((lon + 180) / 360) * side) - n / 2,
    y = Math.round(((1 - mercator(lat)) / 2) * side) - n / 2;
  const url = (i, j) =>
    japan
      ? "https://cyberjapandata.gsi.go.jp/xyz/seamlessphoto/" +
        z +
        "/" +
        (x + i) +
        "/" +
        (y + j) +
        ".jpg"
      : "https://tiles.arcgis.com/tiles/yG5s3afENB5iO9fj/arcgis/rest/services/NYC_Orthos_2022/MapServer/tile/" +
        z +
        "/" +
        (y + j) +
        "/" +
        (x + i);
  return {
    box: [
      ((x + n / 2) / side) * 360 - 180,
      1 - ((y + n / 2) * 2) / side,
      (360 * n) / side,
      (2 * n) / side,
    ],
    image: mosaic(n, 256, url, signal),
    credit: japan
      ? "GSI Japan · seamless aerial photography"
      : "NYC Orthos 2022 · City of New York",
  };
}
export function imagery(gpu) {
  const layers = [3072, 1024, 2048, 1536].map((size) => ({
    texture: gpu.createTexture({
      size: [size, size],
      format: "rgba8unorm",
      usage:
        GPUTextureUsage.TEXTURE_BINDING |
        GPUTextureUsage.COPY_DST |
        GPUTextureUsage.RENDER_ATTACHMENT,
    }),
    box: [0, 0, 1, 1],
    opacity: 0,
  }));
  const credit = document.createElement("span");
  document.querySelector("small").append(credit);
  let revision = 0,
    timer,
    last,
    controller;
  async function load(i, get, signal) {
    try {
      const tile = get();
      if (!tile) {
        if (i === 3) {
          layers[i].opacity = 0;
          layers[i].since = 0;
          credit.textContent = "";
          revision++;
        }
        return;
      }
      const img = await tile.image;
      if (signal.aborted) {
        img.close();
        return;
      }
      const layer = layers[i];
      gpu.queue.copyExternalImageToTexture(
        { source: img },
        { texture: layer.texture },
        [img.width, img.height],
      );
      img.close();
      layer.box = tile.box;
      layer.since = performance.now();
      revision++;
      if (tile.credit) credit.textContent = " · " + tile.credit;
    } catch (e) {
      if (!signal.aborted) console.warn("Imagery fallback", i, e.message);
    }
  }
  function request(lat, lon, manual) {
    lon = wrap(lon);
    clearTimeout(timer);
    if (Math.abs(lat) > 83) return;
    if (
      last &&
      Math.abs(lat - last[0]) < 0.025 &&
      Math.abs(wrap(lon - last[1])) * Math.cos((lat * Math.PI) / 180) < 0.025
    )
      return;
    timer = setTimeout(
      () => {
        last = [lat, lon];
        controller?.abort();
        controller = new AbortController();
        const { signal } = controller;
        load(0, () => nasa(lat, lon, signal), signal);
        load(1, () => sentinel(lat, lon, 2.4, 1024, signal), signal);
        load(2, () => sentinel(lat, lon, 0.18, 2048, signal), signal);
        load(3, () => aerial(lat, lon, signal), signal);
      },
      manual ? 420 : 0,
    );
  }
  return {
    request,
    views: layers.map((l) => l.texture.createView()),
    tick() {
      const now = performance.now();
      for (const l of layers)
        if (l.since) {
          l.opacity = Math.min(1, (now - l.since) / 650);
          revision++;
          if (l.opacity === 1) l.since = 0;
        }
      return revision;
    },
    values: () => [
      ...layers.flatMap((l) => l.box),
      ...layers.map((l) => l.opacity),
    ],
  };
}
