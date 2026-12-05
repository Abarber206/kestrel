// breakout.js - knock out the bricks. Move the paddle with the mouse or the arrow keys.
// Click or press Space to launch the ball.

const W = 400, H = 320;
const win = new Window("Breakout", W, H);
const ROWS = 5, COLS = 10, BW = W / COLS, BH = 14, TOP = 40;
const rowColors = ["#e04040", "#e07a2e", "#e0c040", "#50c050", "#4090e0"];

let bricks, paddle = W / 2, ball, lives, score, level = 1, keys = 0;

function newGame() { lives = 3; score = 0; level = 1; newLevel(); }
function newLevel() {
    bricks = [];
    for (let r = 0; r < ROWS; r++) for (let c = 0; c < COLS; c++) bricks.push({ r, c, alive: true });
    resetBall();
}
function resetBall() { ball = { x: paddle, y: H - 40, dx: 0, dy: 0, stuck: true }; }
function launch() {
    if (!ball.stuck) return;
    const speed = 3 + level * 0.5;
    ball.dx = (Math.random() < 0.5 ? -1 : 1) * speed * 0.6;
    ball.dy = -speed;
    ball.stuck = false;
}

function frame() {
    paddle = Math.max(30, Math.min(W - 30, paddle + keys * 7));
    if (ball.stuck) ball.x = paddle;
    else {
        ball.x += ball.dx;
        ball.y += ball.dy;
        if (ball.x < 5 || ball.x > W - 5) { ball.dx = -ball.dx; ball.x = Math.max(5, Math.min(W - 5, ball.x)); playNote("C4", 20); }
        if (ball.y < 5) { ball.dy = Math.abs(ball.dy); playNote("C4", 20); }
        // the paddle: where the ball hits decides the angle
        if (ball.dy > 0 && ball.y > H - 30 && ball.y < H - 18 && Math.abs(ball.x - paddle) < 34) {
            const speed = Math.hypot(ball.dx, ball.dy);
            const angle = (ball.x - paddle) / 34 * 1.1;
            ball.dx = speed * Math.sin(angle);
            ball.dy = -speed * Math.cos(angle);
            playNote("G4", 30, "triangle");
        }
        for (const b of bricks) {
            if (!b.alive) continue;
            const bx = b.c * BW, by = TOP + b.r * BH;
            if (ball.x > bx && ball.x < bx + BW && ball.y > by && ball.y < by + BH) {
                b.alive = false;
                ball.dy = -ball.dy;
                score += (ROWS - b.r) * 10;
                playNote(300 + (ROWS - b.r) * 120, 40, "square", 40);
                break;
            }
        }
        if (ball.y > H) {
            lives--;
            systemSound("error");
            if (lives > 0) resetBall();
        }
        if (bricks.every(b => !b.alive)) { level++; playNote("C6", 120); playNote("E6", 120, "square", 50, 120); newLevel(); }
    }
    draw();
    if (lives > 0) requestAnimationFrame(frame);
}

function draw() {
    win.clear("#101820");
    for (const b of bricks) if (b.alive) {
        win.fillRect(b.c * BW + 1, TOP + b.r * BH + 1, BW - 2, BH - 2, rowColors[b.r]);
    }
    win.fillRect(paddle - 30, H - 24, 60, 8, "#d0d0d0");
    win.circle(ball.x, ball.y, 5, "white");
    win.text(8, 10, "Score " + score, "white");
    win.text(W / 2 - 28, 10, "Level " + level, "gray");
    win.text(W - 72, 10, "Lives " + lives, "white");
    if (ball.stuck && lives > 0) win.textCenter(H / 2 + 30, "Click or Space to launch", "gray");
    if (lives <= 0) {
        win.textCenter(H / 2 - 10, "GAME OVER", "white", 2);
        win.textCenter(H / 2 + 24, "Click to play again", "gray");
    }
}

win.onmousemove = x => { paddle = Math.max(30, Math.min(W - 30, x)); };
win.onmousedown = () => { if (lives <= 0) { newGame(); requestAnimationFrame(frame); } else launch(); };
win.onkey = key => {
    if (key === "ArrowLeft") keys = -1, setTimeout(() => keys = 0, 120);
    if (key === "ArrowRight") keys = 1, setTimeout(() => keys = 0, 120);
    if (key === " ") lives > 0 ? launch() : (newGame(), requestAnimationFrame(frame));
};

newGame();
requestAnimationFrame(frame);
