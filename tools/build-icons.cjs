// Run from the repo root with @resvg/resvg-js available in NODE_PATH.
const { readFileSync, writeFileSync } = require('node:fs');
const { Resvg } = require('@resvg/resvg-js');
const svg = readFileSync('client/src/orbnet.svg', 'utf8');
function png(size, inset) {
  const source = inset === undefined ? svg.replaceAll('#65edd6', '#fff') :
    svg.replace(/<svg[^>]*>/, tag => tag +
      `<rect x="${inset}" y="${inset}" width="${32-2*inset}" height="${32-2*inset}" rx="6" fill="#101c30"/>` +
      `<g transform="translate(${inset+2} ${inset+2}) scale(${(28-2*inset)/32})">`)
      .replace('</svg>', '</g></svg>');
  return new Resvg(source, { fitTo: { mode: 'width', value: size } }).render().asPng();
}
for (const scale of [1, 2])
  writeFileSync('macos/StatusTemplate' + (scale === 2 ? '@2x' : '') + '.png', png(18*scale));

const sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256];
const header = Buffer.alloc(6 + 16*sizes.length);
header.writeUInt16LE(1, 2);
header.writeUInt16LE(sizes.length, 4);
let offset = header.length;
const images = sizes.map((size, index) => {
  const data = png(size, 0);
  const pos = 6 + 16*index;
  header[pos] = header[pos+1] = size & 255;
  header.writeUInt16LE(1, pos+4);
  header.writeUInt16LE(32, pos+6);
  header.writeUInt32LE(data.length, pos+8);
  header.writeUInt32LE(offset, pos+12);
  offset += data.length;
  return data;
});
for (const file of ['shell/orbnet.ico', 'client/build-res/icon.ico'])
  writeFileSync(file, Buffer.concat([header, ...images]));

function chunk(type, body) {
  const tag = Buffer.alloc(8);
  tag.write(type);
  tag.writeUInt32BE(8 + body.length, 4);
  return Buffer.concat([tag, body]);
}
const icons = { icp4:16, icp5:32, icp6:64, ic07:128, ic08:256, ic09:512,
                ic11:32, ic12:64, ic13:256, ic14:512, ic10:1024 };
writeFileSync('macos/OrbNet.icns', chunk('icns', Buffer.concat(
  Object.entries(icons).map(([type, size]) => chunk(type, png(size, 3))))));
writeFileSync('client/build-res/icon.png', png(512, 0));
