JavaScript programs for Kestrel
===============================

Run one from the Terminal: type its name, like snake.js (or just snake when
no other program has that name):

    hello.js        your first program: a window, text, keys and clicks
    snake.js        the classic game (arrow keys)
    breakout.js     knock out the bricks (mouse or arrow keys)
    mandelbrot.js   the Mandelbrot set; click to zoom
    paint.js        draw with the mouse, save as a picture
    sprites.js      pictures and a flying pixel-art sprite
    clock.js        an analog clock
    stars.js        fly through the stars
    tune.js         plays a tune

Or double-click one in Files. To change one, select it in Files and press Edit
(or type: notepad /Programs/JS/hello.js), save, and run it again.

Type js on its own for a JavaScript prompt, where you can try things out.

The Kestrel API
---------------
  print(...)  console.log(...)        write to the terminal
  input("Your name? ")                 read a line from the terminal
  readFile(path)  writeFile(path, s)   files (readFile(path, true) gives an ArrayBuffer)
  setTimeout(f, ms)  setInterval(f, ms)  requestAnimationFrame(f)  performance.now()
  playNote("C4", ms, wave, volume, delay)   waves: square sine triangle saw noise
  systemSound("ding")  playFile("/Music/song.wav")  stopSounds()
  args                                 the words after the file name

  let w = new Window("Title", width, height)
  w.clear(c)  w.fillRect(x, y, w, h, c)  w.rect(...)  w.line(x0, y0, x1, y1, c, thickness)
  w.circle(x, y, r, c)  w.ring(x, y, r, c)  w.pixel(x, y, c)  w.polygon([[x, y], ...], c)
  w.text(x, y, words, c, size)  w.textCenter(y, words, c, size)  w.button(x, y, w, h, label)
  w.pixels         a Uint32Array of the window's pixels, 0xRRGGBB each (fast!)
  let img = loadImage("/Pictures/Kestrel at dusk.bmp")   or   new Image(width, height)
  w.drawImage(img, x, y)   w.drawImage(img, x, y, "magenta")  (magenta pixels see-through)
  img.width  img.height  img.pixels  img.get(x, y)  img.set(x, y, c)
  w.width  w.height  w.title = "..."  w.resizable()  w.close()  w.show()
  w.onkey = key => ...                 key is "a", "Enter", "ArrowUp", "F1", ...
  w.onmousedown / onmouseup / onmousemove = (x, y, buttons) => ...
  w.ondblclick  w.onresize = (width, height) => ...  w.onclose

Colours can be names ("orange", "kestrel"), "#rrggbb", rgb(r, g, b), hsl(h, s, l) or 0xRRGGBB.
Whatever you draw shows up when your code finishes running; w.show() shows it right away.
A program keeps running while it has a window open or a timer waiting.

The JavaScript engine is QuickJS by Fabrice Bellard and Charlie Gordon (MIT license).
