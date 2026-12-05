// hello.js - your first Kestrel JavaScript program.
// Run it from the Terminal with:  js /Programs/JS/hello.js
// (or double-click it in Files). Change it in Notepad and run it again!

print("Hello from JavaScript on Kestrel!");

const win = new Window("Hello, JavaScript", 360, 220);

function draw(message) {
    win.clear("#203048");
    win.circle(70, 110, 46, "kestrel");          // colours: names, "#rrggbb", rgb(r, g, b) or 0xRRGGBB
    win.circle(70, 110, 30, "#203048");
    win.text(140, 60, "Hello!", "white", 3);       // text(x, y, words, colour, size)
    win.text(140, 120, message, "skyblue");
    win.text(140, 180, "Press a key or click", "gray");
}

draw("I'm a Kestrel window.");

win.onkey = key => {
    draw("You pressed " + key);
    playNote("C5", 80, "sine");
};

win.onmousedown = (x, y) => {
    win.circle(x, y, 6, hsl(Math.random() * 360, 80, 60));
    playNote("E5", 60, "triangle");
};
