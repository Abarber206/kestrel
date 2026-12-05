// Boot Kestrel in the v86 browser emulator under Node, type a command,
// print the serial log and dump the screen to a PPM file.
// usage: node v86_test.mjs <libv86.mjs> <v86.wasm> <bios dir> <image> <out.ppm> [text]
import fs from "node:fs";

const [libPath, wasmPath, biosDir, imgPath, outPpm, text = "mem\n"] = process.argv.slice(2);
const { V86 } = await import(libPath);

const ab = (p) => { const b = fs.readFileSync(p); return b.buffer.slice(b.byteOffset, b.byteOffset + b.length); };

const emulator = new V86({
    wasm_path: wasmPath,
    memory_size: 64 * 1024 * 1024,
    vga_memory_size: 8 * 1024 * 1024,
    bios: { buffer: ab(`${biosDir}/seabios.bin`) },
    vga_bios: { buffer: ab(`${biosDir}/vgabios.bin`) },
    hda: { buffer: ab(imgPath) },
    autostart: true,
});

let serial = "";
emulator.add_listener("serial0-output-byte", (b) => { serial += String.fromCharCode(b); });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const start = Date.now();
while (!serial.includes("boot complete") && Date.now() - start < 60000) await sleep(200);
console.log(`boot took ${((Date.now() - start) / 1000).toFixed(1)}s`);
await sleep(1500);

// several pieces of text can be separated by "|||"; each is typed 2.5 s apart
for (const part of text.replace(/\\n/g, "\n").split("|||")) {
    emulator.keyboard_send_text(part);
    await sleep(2500);
}

// dump the SVGA framebuffer
const vga = emulator.v86.cpu.devices.vga;
const w = vga.svga_width, h = vga.svga_height, bpp = vga.svga_bpp;
console.log(`svga ${w}x${h}x${bpp} enabled=${vga.svga_enabled}`);
if (w && h) {
    const mem = vga.svga_memory;
    const px = Buffer.alloc(w * h * 3);
    const bytes = bpp / 8;
    for (let i = 0; i < w * h; i++) {
        px[i * 3] = mem[i * bytes + 2];
        px[i * 3 + 1] = mem[i * bytes + 1];
        px[i * 3 + 2] = mem[i * bytes];
    }
    fs.writeFileSync(outPpm, Buffer.concat([Buffer.from(`P6\n${w} ${h}\n255\n`), px]));
}
console.log(serial);
emulator.stop();
process.exit(0);
