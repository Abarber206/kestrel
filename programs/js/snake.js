// snake.js - the classic. Arrow keys steer (or click/tap where to turn), eat the orange
// dots, don't bite yourself. P pauses, Space (or a click) starts again.

const CELL = 16, COLS = 24, ROWS = 18;
const win = new Window("Snake", COLS * CELL, ROWS * CELL + 24);

let snake, dir, nextDir, food, score, best = 0, alive, paused;

function reset() {
    snake = [{ x: 8, y: 9 }, { x: 7, y: 9 }, { x: 6, y: 9 }];
    dir = nextDir = { x: 1, y: 0 };
    score = 0;
    alive = true;
    paused = false;
    placeFood();
}

function placeFood() {
    do {
        food = { x: Math.floor(Math.random() * COLS), y: Math.floor(Math.random() * ROWS) };
    } while (snake.some(s => s.x === food.x && s.y === food.y));
}

function step() {
    if (!alive || paused) return;
    dir = nextDir;
    const head = { x: (snake[0].x + dir.x + COLS) % COLS, y: (snake[0].y + dir.y + ROWS) % ROWS };
    if (snake.some(s => s.x === head.x && s.y === head.y)) {
        alive = false;
        best = Math.max(best, score);
        systemSound("error");
        return draw();
    }
    snake.unshift(head);
    if (head.x === food.x && head.y === food.y) {
        score += 10;
        playNote("A5", 60, "square", 40);
        playNote("E6", 80, "square", 40, 60);
        placeFood();
    } else {
        snake.pop();
    }
    draw();
}

function draw() {
    win.clear("#14281c");
    for (let x = 0; x < COLS; x++)
        for (let y = (x & 1); y < ROWS; y += 2) win.fillRect(x * CELL, y * CELL, CELL, CELL, "#183020");
    win.circle(food.x * CELL + 8, food.y * CELL + 8, 6, "kestrel");
    snake.forEach((s, i) => {
        win.fillRect(s.x * CELL + 1, s.y * CELL + 1, CELL - 2, CELL - 2, i ? "#6fd36f" : "#c8ff8c");
    });
    win.fillRect(0, ROWS * CELL, COLS * CELL, 24, "#c0c0c0");
    win.text(8, ROWS * CELL + 4, "Score " + score, "black");
    win.text(COLS * CELL - 100, ROWS * CELL + 4, "Best " + best, "black");
    if (!alive) {
        win.textCenter(ROWS * CELL / 2 - 24, "GAME OVER", "white", 2);
        win.textCenter(ROWS * CELL / 2 + 12, "Space or click to play again", "white");
    } else if (paused) {
        win.textCenter(ROWS * CELL / 2 - 8, "PAUSED", "white", 2);
    }
}

win.onkey = key => {
    const turns = { ArrowUp: { x: 0, y: -1 }, ArrowDown: { x: 0, y: 1 }, ArrowLeft: { x: -1, y: 0 }, ArrowRight: { x: 1, y: 0 } };
    const t = turns[key];
    if (t && (t.x !== -dir.x || t.y !== -dir.y)) nextDir = t;   // no turning straight back
    if (key === " " && !alive) { reset(); draw(); }
    if (key === "p" || key === "P") { paused = !paused; draw(); }
};

// clicks and taps: turn towards the side of the snake's head that was clicked
win.onmousedown = (x, y) => {
    if (!alive) { reset(); draw(); return; }
    const dx = x - (snake[0].x * CELL + 8), dy = y - (snake[0].y * CELL + 8);
    const t = Math.abs(dx) > Math.abs(dy) ? { x: Math.sign(dx), y: 0 } : { x: 0, y: Math.sign(dy) };
    if ((t.x || t.y) && (t.x !== -dir.x || t.y !== -dir.y)) nextDir = t;
};

reset();
draw();
setInterval(step, 110);
