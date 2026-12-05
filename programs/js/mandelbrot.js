// mandelbrot.js - the Mandelbrot set, drawn straight into the window's pixels.
// Click to zoom in there, right-click to zoom out, R to start over.

const W = 400, H = 300;
const win = new Window("Mandelbrot", W, H);
let cx = -0.6, cy = 0, scale = 3.2 / W, row = 0, job = 0;

// a palette of 256 colours, from deep blue through orange to white
const palette = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
    const t = i / 255;
    palette[i] = rgb(9 * (1 - t) * t * t * t * 255, 15 * (1 - t) ** 2 * t * t * 255, 8.5 * (1 - t) ** 3 * t * 255);
}

function render() {
    const myJob = ++job;
    row = 0;
    win.title = "Mandelbrot - drawing...";
    const px = win.pixels;
    const maxIter = Math.min(1000, Math.floor(60 + 30 * Math.log2(3.2 / W / scale + 1)));
    function someRows() {
        if (myJob !== job) return;            // a newer click started a new picture
        const t0 = performance.now();
        while (row < H && performance.now() - t0 < 40) {
            const y0 = cy + (row - H / 2) * scale;
            for (let x = 0; x < W; x++) {
                const x0 = cx + (x - W / 2) * scale;
                let a = 0, b = 0, i = 0;
                while (a * a + b * b < 4 && i < maxIter) {
                    const t = a * a - b * b + x0;
                    b = 2 * a * b + y0;
                    a = t;
                    i++;
                }
                px[row * W + x] = i === maxIter ? 0 : palette[(i * 7) & 255];
            }
            row++;
        }
        win.show();
        if (row < H) setTimeout(someRows, 0);
        else win.title = "Mandelbrot - click to zoom (x" + Math.round(3.2 / W / scale) + ")";
    }
    someRows();
}

win.onmousedown = (x, y, buttons) => {
    cx += (x - W / 2) * scale;
    cy += (y - H / 2) * scale;
    scale *= buttons & 2 ? 2.5 : 0.4;
    render();
};
win.onkey = key => {
    if (key === "r" || key === "R") { cx = -0.6; cy = 0; scale = 3.2 / W; render(); }
};

render();
