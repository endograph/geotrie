const { createCanvas, loadImage } = require("@napi-rs/canvas");
const fs = require("node:fs");
async function build() {
  const earth = await loadImage(process.argv[2]);
  const tile = createCanvas(1024, 1024),
    ctx = tile.getContext("2d");
  for (let y = 0; y < 8; y++)
    for (let x = 0; x < 16; x++) {
      ctx.drawImage(earth, x * 1024, y * 1024, 1024, 1024, 0, 0, 1024, 1024);
      fs.writeFileSync(
        "media/earth-" + x + "-" + y + ".jpg",
        tile.toBuffer("image/jpeg", 94),
      );
    }
}
build();
