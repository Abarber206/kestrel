// sprites.js - pictures and sprites. Loads a .bmp as the background, makes a little
// pixel-art bird from text, and flies it after the mouse (or the arrow keys).

const bg = loadImage("/Pictures/Kestrel at dusk.bmp");     // any .bmp works, try your own
const win = new Window("Sprites", bg.width, bg.height);

// each letter is a colour; "." is see-through
const art = [
    "....bbb.........",
    "...bbbbb........",
    "..bbwkbbb.......",
    "yybbbbbbbb......",
    "...bbbbbbbbbb...",
    "....dbbbbbbbbbb.",
    ".....dd.bbbddddd",
    "........dd...ddd",
];
const paint = { b: "#8b5a2b", d: "#4a2e14", w: "white", k: "black", y: "gold" };
const SCALE = 3;
const bird = new Image(art[0].length * SCALE, art.length * SCALE, "magenta");   // magenta = see-through
art.forEach((line, y) => [...line].forEach((ch, x) => {
    if (ch === ".") return;
    for (let dy = 0; dy < SCALE; dy++) for (let dx = 0; dx < SCALE; dx++) bird.set(x * SCALE + dx, y * SCALE + dy, paint[ch]);
}));

let x = 40, y = 40, tx = 80, ty = 130, t = 0;
function frame() {
    x += (tx - x) * 0.08;
    y += (ty - y) * 0.08 + Math.sin(t += 0.15) * 0.6;   // a little flap
    win.drawImage(bg, 0, 0);
    win.drawImage(bird, x - bird.width / 2, y - bird.height / 2, "magenta");
    win.text(6, 4, "Move the mouse", "white");
    requestAnimationFrame(frame);
}

win.onmousemove = (mx, my) => { tx = mx; ty = my; };
win.onkey = key => {
    if (key === "ArrowLeft") tx -= 20;
    if (key === "ArrowRight") tx += 20;
    if (key === "ArrowUp") ty -= 20;
    if (key === "ArrowDown") ty += 20;
};
requestAnimationFrame(frame);
