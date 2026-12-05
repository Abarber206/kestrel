// Kestrel JavaScript: the friendly API, built on the native functions in js.c (passed in as k).
// This runs before every script and before the prompt. Everything here is plain JavaScript.
(function (k) {
    "use strict";
    const g = globalThis;

    // ---------------------------------------------------------------- printing
    function inspect(v, depth = 0, seen = new Set()) {
        switch (typeof v) {
        case "string": return depth ? JSON.stringify(v) : v;
        case "number": return Object.is(v, -0) ? "-0" : String(v);
        case "bigint": return v + "n";
        case "undefined": return "undefined";
        case "boolean": return String(v);
        case "symbol": return v.toString();
        case "function": {
            if (/^class\b/.test(Function.prototype.toString.call(v))) return "[class " + (v.name || "(anonymous)") + "]";
            return "[Function " + (v.name || "(anonymous)") + "]";
        }
        }
        if (v === null) return "null";
        if (v instanceof Error) {
            if (!v.stack) return String(v);
            let lines = v.stack.replace(/\s+$/, "").split("\n");
            if (lines.length > 12) {
                /* deep recursion makes very long traces: keep the two ends */
                const more = lines.length - 10;
                lines = [...lines.slice(0, 6), "    ... " + more + " more ...", ...lines.slice(-4)];
            }
            return String(v) + "\n" + lines.join("\n");
        }
        if (seen.has(v)) return "[Circular]";
        if (v instanceof Date) return isNaN(v) ? "Invalid Date" : v.toISOString();
        if (v instanceof RegExp) return String(v);
        if (v instanceof Promise) return "Promise { … }";
        if (depth > 2) return Array.isArray(v) ? "[Array]" : "[Object]";
        seen.add(v);
        const inner = x => inspect(x, depth + 1, seen);
        let out;
        if (Array.isArray(v) || ArrayBuffer.isView(v)) {
            const items = [];
            const n = Math.min(v.length, 100);
            for (let i = 0; i < n; i++) items.push(i in v ? inner(v[i]) : "<empty>");
            if (v.length > n) items.push("… " + (v.length - n) + " more");
            const name = Array.isArray(v) ? "" : v.constructor.name + "(" + v.length + ") ";
            out = name + wrap("[", items, "]");
        } else if (v instanceof Map) {
            out = "Map(" + v.size + ") " + wrap("{", [...v].slice(0, 50).map(([a, b]) => inner(a) + " => " + inner(b)), "}");
        } else if (v instanceof Set) {
            out = "Set(" + v.size + ") " + wrap("{", [...v].slice(0, 50).map(inner), "}");
        } else {
            const keys = Object.keys(v);
            const items = keys.slice(0, 50).map(key => (/^[A-Za-z_$][\w$]*$/.test(key) ? key : JSON.stringify(key)) + ": " + inner(v[key]));
            if (keys.length > 50) items.push("… " + (keys.length - 50) + " more");
            const proto = Object.getPrototypeOf(v);
            const name = proto && proto !== Object.prototype && proto.constructor && proto.constructor.name ? proto.constructor.name + " " : "";
            out = name + wrap("{", items, "}");
        }
        seen.delete(v);
        return out;
    }
    function wrap(open, items, close) {
        if (!items.length) return open + close;
        const one = open + " " + items.join(", ") + " " + close;
        if (one.length <= 72 && !one.includes("\n")) return one;
        return open + "\n  " + items.map(s => s.replace(/\n/g, "\n  ")).join(",\n  ") + "\n" + close;
    }
    const line = args => args.map(a => typeof a === "string" ? a : inspect(a)).join(" ");

    g.print = (...args) => k.write(line(args) + "\n");
    const counts = new Map(), timers_ = new Map();
    g.console = {
        log: g.print, info: g.print, debug: g.print,
        warn: (...a) => k.write(line(a) + "\n"),
        error: (...a) => k.write(line(a) + "\n"),
        clear: () => k.write("\f"),
        count(label = "default") { counts.set(label, (counts.get(label) || 0) + 1); g.print(label + ": " + counts.get(label)); },
        time(label = "default") { timers_.set(label, k.now()); },
        timeEnd(label = "default") { g.print(label + ": " + (k.now() - (timers_.get(label) ?? k.now())).toFixed(1) + " ms"); timers_.delete(label); },
        assert(ok, ...a) { if (!ok) g.print("Assertion failed" + (a.length ? ": " + line(a) : "")); },
        table(rows) { for (const r of Object.values(rows)) g.print(inspect(r)); },
    };

    function report(e) {
        k.write("Uncaught " + (e instanceof Error ? inspect(e) : inspect(e, 1)) + "\n");
    }

    // ---------------------------------------------------------------- time
    let timers = new Map(), nextId = 1;
    function addTimer(fn, ms, repeat, args) {
        if (typeof fn !== "function") throw new TypeError("setTimeout/setInterval need a function");
        ms = Math.max(0, +ms || 0);
        const id = nextId++;
        timers.set(id, { fn, ms: repeat ? Math.max(ms, 1) : ms, due: k.now() + ms, repeat, args });
        return id;
    }
    g.setTimeout = (fn, ms, ...args) => addTimer(fn, ms, false, args);
    g.setInterval = (fn, ms, ...args) => addTimer(fn, ms, true, args);
    g.clearTimeout = g.clearInterval = id => { timers.delete(id); };
    g.requestAnimationFrame = fn => addTimer(fn, 16, false, null);
    g.cancelAnimationFrame = g.clearTimeout;
    g.performance = { now: () => k.now() };
    g.sleep = ms => k.sleep(Math.max(0, +ms || 0));

    // the event loop in js.c calls these
    g.__runTimers = () => {
        const now = k.now();
        const due = [...timers].filter(([, t]) => t.due <= now).sort((a, b) => a[1].due - b[1].due || a[0] - b[0]);
        for (const [id, t] of due) {
            if (!timers.has(id)) continue;           // cleared by an earlier callback
            if (t.repeat) t.due = Math.max(t.due + t.ms, now); else timers.delete(id);
            try { t.args === null ? t.fn(k.now()) : t.fn(...t.args); } catch (e) { report(e); }
        }
    };
    g.__nextWait = () => {
        if (!timers.size) return -1;
        let first = Infinity;
        for (const t of timers.values()) if (t.due < first) first = t.due;
        return Math.max(0, first - k.now());
    };
    g.__stopTimers = () => { timers.clear(); };
    g.__inspect = v => inspect(v, 0);
    g.__report = report;

    // ---------------------------------------------------------------- terminal and files
    g.input = (prompt = "") => { if (prompt !== "") k.write(String(prompt)); return k.readLine(); };
    g.readFile = (path, binary = false) => k.readFile(String(path), !!binary);
    g.writeFile = (path, data) => {
        if (ArrayBuffer.isView(data)) data = data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength);
        return k.writeFile(String(path), data instanceof ArrayBuffer ? data : String(data));
    };
    g.exit = (code = 0) => k.exit(code | 0);

    // ---------------------------------------------------------------- colours
    const clamp = x => Math.max(0, Math.min(255, Math.round(+x || 0)));
    g.rgb = (r, gr, b) => (clamp(r) << 16) | (clamp(gr) << 8) | clamp(b);
    g.hsl = (h, s, l) => {
        h = ((+h % 360) + 360) % 360; s = Math.max(0, Math.min(100, +s)) / 100; l = Math.max(0, Math.min(100, +l)) / 100;
        const c = (1 - Math.abs(2 * l - 1)) * s, x = c * (1 - Math.abs((h / 60) % 2 - 1)), m = l - c / 2;
        const [r, gr, b] = h < 60 ? [c, x, 0] : h < 120 ? [x, c, 0] : h < 180 ? [0, c, x] : h < 240 ? [0, x, c] : h < 300 ? [x, 0, c] : [c, 0, x];
        return g.rgb((r + m) * 255, (gr + m) * 255, (b + m) * 255);
    };
    const named = {
        black: 0x000000, white: 0xffffff, red: 0xff0000, green: 0x008000, lime: 0x00ff00, blue: 0x0000ff,
        yellow: 0xffff00, cyan: 0x00ffff, aqua: 0x00ffff, magenta: 0xff00ff, fuchsia: 0xff00ff, orange: 0xffa500,
        purple: 0x800080, pink: 0xffc0cb, brown: 0xa52a2a, gray: 0x808080, grey: 0x808080, silver: 0xc0c0c0,
        navy: 0x000080, teal: 0x008080, olive: 0x808000, maroon: 0x800000, gold: 0xffd700, skyblue: 0x87ceeb,
        darkgray: 0x404040, darkgrey: 0x404040, lightgray: 0xd3d3d3, lightgrey: 0xd3d3d3, kestrel: 0xe07a2e,
    };
    function color(c) {
        if (typeof c === "number") return c & 0xffffff;
        if (typeof c !== "string") return 0;
        const s = c.trim().toLowerCase();
        if (s in named) return named[s];
        let m;
        if ((m = /^#([0-9a-f]{3})$/.exec(s))) return parseInt(m[1].replace(/./g, "$&$&"), 16);
        if ((m = /^#([0-9a-f]{6})$/.exec(s))) return parseInt(m[1], 16);
        if ((m = /^rgb\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\)$/.exec(s))) return g.rgb(m[1], m[2], m[3]);
        if ((m = /^hsl\(\s*([\d.]+)\s*,\s*([\d.]+)%?\s*,\s*([\d.]+)%?\s*\)$/.exec(s))) return g.hsl(m[1], m[2], m[3]);
        return 0;
    }
    g.color = color;

    // ---------------------------------------------------------------- sound
    const waves = { square: 0, sine: 1, triangle: 2, saw: 3, sawtooth: 3, noise: 4 };
    const semis = { c: -9, d: -7, e: -5, f: -4, g: -2, a: 0, b: 2 };
    function frequency(note) {
        if (typeof note === "number") return note;
        const m = /^([a-g])([#b]?)(-?\d)$/i.exec(String(note).trim());
        if (!m) throw new RangeError("not a note: " + note + " (try 'C4', 'F#5' or a number of Hz)");
        const n = semis[m[1].toLowerCase()] + (m[2] === "#" ? 1 : m[2] === "b" ? -1 : 0) + (m[3] - 4) * 12;
        return 440 * Math.pow(2, n / 12);
    }
    // The sound mixer has 24 voices, so notes far in the future wait here (on a timer)
    // and go to the mixer shortly before they start; a whole tune can be queued at once.
    g.playNote = (note, ms = 200, wave = "square", volume = 50, delay = 0) => {
        const f = Math.round(frequency(note)), w = typeof wave === "number" ? wave : (waves[wave] ?? 0);
        delay = Math.max(0, +delay || 0);
        if (delay <= 150) return k.note(f, ms | 0, w, volume | 0, delay | 0);
        const at = k.now() + delay;
        addTimer(() => k.note(f, ms | 0, w, volume | 0, Math.max(0, at - k.now()) | 0), delay - 100, false, []);
    };
    const sounds = ["startup", "shutdown", "error", "ding", "click", "test", "done"];
    g.systemSound = (name = "ding") => k.sysSound(Math.max(0, sounds.indexOf(name)));
    g.playFile = path => k.playFile(String(path));
    g.stopSounds = () => k.stopSounds();

    // ---------------------------------------------------------------- windows
    const keyNames = {
        10: "Enter", 8: "Backspace", 9: "Tab", 27: "Escape", 0x100: "ArrowUp", 0x101: "ArrowDown",
        0x102: "ArrowLeft", 0x103: "ArrowRight", 0x104: "Home", 0x105: "End", 0x106: "PageUp",
        0x107: "PageDown", 0x108: "Delete",
    };
    for (let i = 1; i <= 10; i++) keyNames[0x108 + i] = "F" + i;
    function keyName(code) {
        if (code in keyNames) return keyNames[code];
        if (code >= 1 && code <= 26) return "Ctrl+" + String.fromCharCode(64 + code);
        return String.fromCharCode(code);
    }

    const windows = new Map();
    const handles = new WeakMap();
    const h = w => {
        const id = handles.get(w);
        if (id === undefined || !windows.has(id)) throw new Error("this window is closed");
        return id;
    };
    class Window {
        constructor(title = "JavaScript", width = 320, height = 240) {
            const id = k.winOpen(String(title), width | 0, height | 0);
            if (id < 0) throw new Error("couldn't open a window (a program can have 8 at most)");
            handles.set(this, id);
            windows.set(id, this);
            this.onkey = this.onmousedown = this.onmouseup = this.onmousemove = null;
            this.ondblclick = this.onresize = this.onclose = null;
            this.mouseX = this.mouseY = 0;
            this.mouseButtons = 0;
            k.fill(id, 0, 0, 4096, 4096, 0);
        }
        get width() { return k.winSize(h(this))[0]; }
        get height() { return k.winSize(h(this))[1]; }
        get isOpen() { return windows.has(handles.get(this)); }
        set title(t) { k.winTitle(h(this), String(t)); }
        resizable(minWidth = 100, minHeight = 60) { k.winResizable(h(this), minWidth | 0, minHeight | 0); return this; }
        close() { const id = handles.get(this); if (windows.has(id)) { windows.delete(id); k.winClose(id); } }
        // drawing (the window shows what you drew when your code returns; show() does it now)
        clear(c = 0) { k.fill(h(this), 0, 0, 4096, 4096, color(c)); return this; }
        fillRect(x, y, w, ht, c) { k.fill(h(this), x | 0, y | 0, w | 0, ht | 0, color(c)); return this; }
        rect(x, y, w, ht, c) { k.rect(h(this), x | 0, y | 0, w | 0, ht | 0, color(c)); return this; }
        line(x0, y0, x1, y1, c, thickness = 1) { k.line(h(this), x0 | 0, y0 | 0, x1 | 0, y1 | 0, color(c), Math.max(0, (thickness | 0) - 1) >> 1); return this; }
        circle(x, y, r, c) { k.disc(h(this), x | 0, y | 0, r | 0, color(c)); return this; }
        ring(x, y, r, c) { k.ring(h(this), x | 0, y | 0, r | 0, color(c)); return this; }
        pixel(x, y, c) { k.pixel(h(this), x | 0, y | 0, color(c)); return this; }
        polygon(points, c) {
            const flat = [];
            for (const p of points) Array.isArray(p) ? flat.push(p[0] | 0, p[1] | 0) : flat.push(p | 0);
            k.polygon(h(this), flat, color(c));
            return this;
        }
        text(x, y, s, c = 0xffffff, scale = 1) { k.text(h(this), x | 0, y | 0, String(s), color(c), Math.max(1, scale | 0)); return this; }
        textCenter(y, s, c = 0xffffff, scale = 1) {
            s = String(s);
            return this.text(((this.width - this.textWidth(s, scale)) / 2) | 0, y, s, c, scale);
        }
        textWidth(s, scale = 1) { return String(s).length * 8 * Math.max(1, scale | 0); }
        bevel(x, y, w, ht, raised = true) { k.bevel(h(this), x | 0, y | 0, w | 0, ht | 0, !!raised); return this; }
        button(x, y, w, ht, label, pressed = false, c = 0) { k.button(h(this), x | 0, y | 0, w | 0, ht | 0, String(label), color(c), !!pressed); return this; }
        drawImage(img, x = 0, y = 0, transparent = null) {
            if (!(img instanceof Image)) throw new TypeError("drawImage needs an Image (from loadImage or new Image)");
            k.blit(h(this), img.pixels, img.width, img.height, x | 0, y | 0, transparent === null ? -1 : color(transparent));
            return this;
        }
        get pixels() { return k.pixels(h(this)); }   // a Uint32Array, one 0xRRGGBB number per pixel
        show() { k.present(h(this)); return this; }
    }
    g.Window = Window;

    // ---------------------------------------------------------------- images
    class Image {
        constructor(width, height, fill = 0) {
            this.width = Math.max(1, width | 0);
            this.height = Math.max(1, height | 0);
            this.pixels = new Uint32Array(this.width * this.height).fill(color(fill));
        }
        get(x, y) { return x >= 0 && y >= 0 && x < this.width && y < this.height ? this.pixels[(y | 0) * this.width + (x | 0)] : 0; }
        set(x, y, c) { if (x >= 0 && y >= 0 && x < this.width && y < this.height) this.pixels[(y | 0) * this.width + (x | 0)] = color(c); return this; }
    }
    g.Image = Image;

    // .bmp pictures: 24- and 32-bit, and 8-, 4- and 1-bit with a palette (what Sketch and Paint save)
    g.loadImage = path => {
        const buf = k.readFile(String(path), true);
        if (!buf) throw new Error("can't open " + path);
        const d = new DataView(buf), b = new Uint8Array(buf);
        if (buf.byteLength < 54 || d.getUint16(0, true) !== 0x4d42) throw new Error(path + " isn't a .bmp picture");
        const start = d.getUint32(10, true), hdr = d.getUint32(14, true);
        const w = d.getInt32(18, true), rawH = d.getInt32(22, true), bpp = d.getUint16(28, true);
        const comp = d.getUint32(30, true), h = Math.abs(rawH);
        if (comp !== 0 && !(comp === 3 && bpp === 32)) throw new Error(path + ": compressed .bmp files aren't supported");
        const img = new Image(w, h);
        const row = ((w * bpp + 31) >> 5) << 2;
        const pal = [];
        if (bpp <= 8) {
            const n = d.getUint32(46, true) || (1 << bpp);
            for (let i = 0; i < n; i++) { const o = 14 + hdr + i * 4; pal.push((b[o + 2] << 16) | (b[o + 1] << 8) | b[o]); }
        }
        for (let y = 0; y < h; y++) {
            const src = start + (rawH > 0 ? h - 1 - y : y) * row, dst = y * w;
            for (let x = 0; x < w; x++) {
                let c;
                if (bpp === 24) { const o = src + x * 3; c = (b[o + 2] << 16) | (b[o + 1] << 8) | b[o]; }
                else if (bpp === 32) { const o = src + x * 4; c = (b[o + 2] << 16) | (b[o + 1] << 8) | b[o]; }
                else if (bpp === 8) c = pal[b[src + x]];
                else if (bpp === 4) c = pal[(b[src + (x >> 1)] >> (x & 1 ? 0 : 4)) & 15];
                else if (bpp === 1) c = pal[(b[src + (x >> 3)] >> (7 - (x & 7))) & 1];
                else throw new Error(path + ": " + bpp + "-bit pictures aren't supported");
                img.pixels[dst + x] = c >>> 0;
            }
        }
        return img;
    };

    g.__event = (type, id, x, y, key, buttons) => {
        const w = windows.get(id);
        if (!w) return;
        const call = (fn, ...a) => { if (typeof fn === "function") try { fn.apply(w, a); } catch (e) { report(e); } };
        switch (type) {
        case 1: call(w.onkey, keyName(key), key); break;
        case 2: w.mouseX = x; w.mouseY = y; w.mouseButtons = buttons; call(w.onmousedown, x, y, buttons); break;
        case 3: w.mouseX = x; w.mouseY = y; w.mouseButtons = buttons; call(w.onmouseup, x, y, buttons); break;
        case 4: w.mouseX = x; w.mouseY = y; w.mouseButtons = buttons; call(w.onmousemove, x, y, buttons); break;
        case 5: windows.delete(id); call(w.onclose); break;
        case 6: call(w.onresize, x, y); break;
        case 7: call(w.ondblclick, x, y, buttons); break;
        }
    };
    g.__windowCount = () => windows.size;
})(__k);
delete globalThis.__k;
