// Packs rendered icon_*.png files into a single Windows .ico container.
// Modern (Vista+) ico files embed PNG data directly, so no pixel conversion is
// needed here. Usage: node tools/pack_icon.mjs <dir-with-pngs> <out.ico>
import fs from 'node:fs';
import path from 'node:path';

const [dir, out] = process.argv.slice(2);
if (!dir || !out) {
  console.error('usage: node pack_icon.mjs <dir> <out.ico>');
  process.exit(1);
}

const sizes = [16, 24, 32, 48, 64, 128, 256];
const entries = [];
for (const size of sizes) {
  const file = path.join(dir, `icon_${size}.png`);
  if (!fs.existsSync(file)) {
    console.error(`missing ${file}`);
    process.exit(1);
  }
  entries.push({ size, png: fs.readFileSync(file) });
}

// ICONDIR (6 bytes) + N * ICONDIRENTRY (16 bytes) + concatenated PNG payloads.
const header = Buffer.alloc(6);
header.writeUInt16LE(0, 0); // reserved
header.writeUInt16LE(1, 2); // type: icon
header.writeUInt16LE(entries.length, 4);

const directory = Buffer.alloc(entries.length * 16);
let offset = 6 + entries.length * 16;
entries.forEach((entry, index) => {
  const base = index * 16;
  directory.writeUInt8(entry.size === 256 ? 0 : entry.size, base); // width (0 = 256)
  directory.writeUInt8(entry.size === 256 ? 0 : entry.size, base + 1); // height
  directory.writeUInt8(0, base + 2); // palette size
  directory.writeUInt8(0, base + 3); // reserved
  directory.writeUInt16LE(1, base + 4); // color planes
  directory.writeUInt16LE(32, base + 6); // bits per pixel
  directory.writeUInt32LE(entry.png.length, base + 8);
  directory.writeUInt32LE(offset, base + 12);
  offset += entry.png.length;
});

fs.writeFileSync(out, Buffer.concat([header, directory, ...entries.map((e) => e.png)]));
console.log(`wrote ${out} (${sizes.length} sizes, ${offset} bytes)`);
