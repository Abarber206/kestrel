// paint.js - draw with the mouse. Pick a colour on the left; C clears; S saves to /Pictures as .bmp.

const W = 480, H = 320, BAR = 40;
const win = new Window("Paint", W, H);
const colors = ["black", "white", "red", "orange", "yellow", "lime", "green", "cyan", "blue", "purple", "magenta", "brown"];
let current = "black", size = 3, lastX = -1, lastY = -1;

function palette() {
    win.fillRect(0, 0, BAR, H, "#c0c0c0");
    colors.forEach((c, i) => {
        win.fillRect(6, 6 + i * 24, 28, 20, c);
        win.rect(6, 6 + i * 24, 28, 20, c === current ? "white" : "gray");
        if (c === current) win.rect(5, 5 + i * 24, 30, 22, "black");
    });
    [2, 4, 8].forEach((s, i) => {
        win.fillRect(4 + i * 12, 296, 10, 20, s === size ? "white" : "#c0c0c0");
        win.circle(9 + i * 12, 306, s / 2 + 1, "black");
    });
}

function canvas() { win.fillRect(BAR, 0, W - BAR, H, "white"); }

win.onmousedown = (x, y) => {
    if (x < BAR) {
        const i = Math.floor((y - 6) / 24);
        if (y < 294 && i >= 0 && i < colors.length) current = colors[i];
        if (y >= 296) size = [2, 4, 8][Math.min(2, Math.floor((x - 4) / 12))] || size;
        palette();
        return;
    }
    win.circle(x, y, size / 2, current);
    lastX = x; lastY = y;
};
win.onmousemove = (x, y, buttons) => {
    if (!(buttons & 1) || x < BAR + size) { lastX = -1; return; }
    if (lastX >= 0) win.line(lastX, lastY, x, y, current, size);
    lastX = x; lastY = y;
};
win.onmouseup = () => { lastX = -1; };
win.onkey = key => {
    if (key === "c" || key === "C") canvas();
    if (key === "s" || key === "S") save();
};

// a 24-bit .bmp file: a small header, then the rows bottom to top
function save() {
    const w = W - BAR, h = H, row = (w * 3 + 3) & ~3, px = win.pixels;
    const buf = new ArrayBuffer(54 + row * h), d = new DataView(buf), b = new Uint8Array(buf);
    d.setUint16(0, 0x4d42, true); d.setUint32(2, buf.byteLength, true); d.setUint32(10, 54, true);
    d.setUint32(14, 40, true); d.setInt32(18, w, true); d.setInt32(22, h, true);
    d.setUint16(26, 1, true); d.setUint16(28, 24, true); d.setUint32(34, row * h, true);
    for (let y = 0; y < h; y++)
        for (let x = 0; x < w; x++) {
            const c = px[y * W + x + BAR], o = 54 + (h - 1 - y) * row + x * 3;
            b[o] = c & 255; b[o + 1] = (c >> 8) & 255; b[o + 2] = (c >> 16) & 255;
        }
    const name = "/Pictures/painting-" + Date.now() % 100000 + ".bmp";
    if (writeFile(name, buf)) { print("Saved " + name); systemSound("done"); }
    else print("Couldn't save " + name);
}

canvas();
palette();
