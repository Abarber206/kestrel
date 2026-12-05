// stars.js - flying through a starfield, with requestAnimationFrame. Move the mouse to steer.

const W = 400, H = 300;
const win = new Window("Stars", W, H).resizable(200, 150);
let cx = 0, cy = 0;
const stars = Array.from({ length: 300 }, () => newStar(true));

function newStar(anywhere) {
    return { x: (Math.random() - 0.5) * 2, y: (Math.random() - 0.5) * 2, z: anywhere ? Math.random() : 1 };
}

let last = performance.now();
function frame(now) {
    const dt = Math.min(50, now - last) / 1000;
    last = now;
    const w = win.width, h = win.height;
    win.clear("black");
    for (const s of stars) {
        s.z -= dt * 0.4;
        s.x += cx * dt * 0.3;
        s.y += cy * dt * 0.3;
        if (s.z <= 0.02) Object.assign(s, newStar(false));
        const sx = w / 2 + (s.x / s.z) * w / 2, sy = h / 2 + (s.y / s.z) * h / 2;
        if (sx < 0 || sx >= w || sy < 0 || sy >= h) { Object.assign(s, newStar(false)); continue; }
        const b = Math.min(255, (1 - s.z) * 300);
        const size = s.z < 0.25 ? 2 : s.z < 0.5 ? 1 : 0;
        if (size) win.circle(sx, sy, size, rgb(b, b, b));
        else win.pixel(sx, sy, rgb(b, b, b));
    }
    requestAnimationFrame(frame);
}

win.onmousemove = (x, y) => { cx = (win.width / 2 - x) / win.width; cy = (win.height / 2 - y) / win.height; };
requestAnimationFrame(frame);
