// clock.js - an analog clock that ticks, drawn fresh every second.

const S = 220, R = 96;
const win = new Window("Clock", S, S);

function hand(angle, length, width, color) {
    const a = (angle - 90) * Math.PI / 180;
    win.line(S / 2, S / 2, S / 2 + Math.cos(a) * length, S / 2 + Math.sin(a) * length, color, width);
}

function draw() {
    const now = new Date();
    const h = now.getHours() % 12, m = now.getMinutes(), s = now.getSeconds();
    win.clear("#203048");
    win.circle(S / 2, S / 2, R + 6, "#c0c0c0");
    win.circle(S / 2, S / 2, R, "white");
    for (let i = 0; i < 60; i++) {
        const a = i * 6 * Math.PI / 180, r1 = i % 5 ? R - 6 : R - 12;
        win.line(S / 2 + Math.sin(a) * r1, S / 2 - Math.cos(a) * r1, S / 2 + Math.sin(a) * (R - 2), S / 2 - Math.cos(a) * (R - 2), i % 5 ? "gray" : "black", i % 5 ? 1 : 3);
    }
    hand(h * 30 + m / 2, R * 0.5, 5, "black");
    hand(m * 6 + s / 10, R * 0.75, 3, "black");
    hand(s * 6, R * 0.85, 1, "kestrel");
    win.circle(S / 2, S / 2, 5, "kestrel");
    const two = n => String(n).padStart(2, "0");
    win.title = "Clock " + two(now.getHours()) + ":" + two(m) + ":" + two(s);
}

draw();
setInterval(draw, 1000);
