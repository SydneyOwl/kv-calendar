// Optional regeneration only, with Node.js and sharp 0.35.6:
// node tools/make-weather-icons.cjs <QWeather release root> <Bootstrap Icons release root>
// https://github.com/qwd/Icons/tree/v1.8.0
// https://github.com/twbs/icons/tree/v1.13.1
const fs = require('node:fs');
const path = require('node:path');
const sharp = require('sharp');

const [, , weather, bootstrap] = process.argv;
const side = 88;

async function icon(root, name, code) {
    const file = path.join(root, 'icons', name + '.svg');
    // Supersample the original 16x16 paths before quantizing their alpha.
    const alpha = await sharp(file, { density: 72 * side * 4 / 16 })
        .resize(side, side).extractChannel('alpha').raw().toBuffer();
    if (alpha.length !== side * side || !alpha.some(a => a === 255))
        throw new Error('Invalid icon ' + file);
    const record = Buffer.alloc(2 + alpha.length / 2);
    record.writeInt16LE(code);
    for (let i = 0; i < alpha.length; i += 2)
        record[2 + i / 2] = (Math.round(alpha[i] / 17) << 4) | Math.round(alpha[i + 1] / 17);
    return record;
}

async function main() {
    // Match current conditions only, excluding moon phases, warnings and fill variants.
    const codes = fs.readdirSync(path.join(weather, 'icons'))
        .filter(name => /^(?:[1345]\d\d|90[01])\.svg$/.test(name)).sort();
    if (codes.length !== 61)
        throw new Error('Expected QWeather Icons v1.8.0');
    const parts = [await icon(weather, 999, 999)];
    for (const file of codes) {
        const code = parseInt(file, 10);
        parts.push(await icon(weather, code, code));
    }
    parts.push(await icon(bootstrap, 'sunrise', -2),
               await icon(bootstrap, 'sunset', -3),
               await icon(bootstrap, 'geo-alt', -4));
    for (const [root, name] of [[weather, 'QWeather-Icons'], [bootstrap, 'Bootstrap-Icons']]) {
        const license = fs.readFileSync(path.join(root, 'LICENSE'));
        fs.writeFileSync(path.join(__dirname, '..', 'licenses', 'LICENSE.' + name), license);
        parts.push(Buffer.from('\n' + name + '\n'), license);
    }
    fs.writeFileSync(path.join(__dirname, '..', 'assets', 'weather-icons.bin'), Buffer.concat(parts));
}

main().catch(error => {
    console.error(error);
    process.exitCode = 1;
});
