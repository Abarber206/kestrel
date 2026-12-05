"""Pages that ship on Kestrel's disk, in /System/Web (Kestrel Web's home page and guide)."""

HOME = """<html><head><title>Kestrel Web Home</title></head><body>
<center><h1>Kestrel Web</h1>
<i>A small browser for a small operating system</i></center>
<hr>
<h3>On this computer</h3>
<ul>
<li><a href="guide.html">What's new in Kestrel 0.5</a></li>
<li><a href="/Welcome to Kestrel.txt">Welcome to Kestrel</a> (a text file)</li>
<li><a href="/Programs/README.txt">About the programs</a></li>
</ul>
<h3>The internet, on a real PC</h3>
<p>Plug in an Ethernet cable and Kestrel can open any site that still offers plain <b>http://</b> pages.
These were made with old computers in mind:</p>
<ul>
<li><a href="http://frogfind.com/">FrogFind</a> - a search engine that simplifies pages for vintage computers</li>
<li><a href="http://68k.news/">68k.news</a> - news headlines for old computers</li>
<li><a href="http://info.cern.ch/">info.cern.ch</a> - the very first website, from 1991</li>
<li><a href="http://www.textfiles.com/">textfiles.com</a> - text files from the bulletin board days</li>
<li><a href="http://example.com/">example.com</a></li>
</ul>
<h3>The internet, in the browser version</h3>
<p>Inside a web browser, Kestrel's network goes through the browser itself, which only lets it visit
sites that allow it. These do:</p>
<ul>
<li><a href="http://abarber206.github.io/kestrel/docs/web/">Kestrel's own web site</a> (with a sound to download)</li>
<li><a href="https://en.wikipedia.org/api/rest_v1/page/html/Common_kestrel">Wikipedia: the common kestrel</a> - click the links to keep reading</li>
<li><a href="https://raw.githubusercontent.com/Abarber206/kestrel/main/README.md">Kestrel's README on GitHub</a></li>
</ul>
<hr>
<p><small>Tips: drag the page up and down to scroll, or use the arrow keys and Page Up/Down.
Just start typing to enter an address. Files that aren't web pages are saved to the Downloads folder.</small></p>
</body></html>
"""

GUIDE = """<html><head><title>What's new in Kestrel 0.5</title></head><body>
<h1>Kestrel 0.5</h1>
<p><a href="home.html">Back to the home page</a></p>
<h2>Windows you can resize</h2>
<p>Drag the bottom-right corner (or any edge) of the Terminal, Files, Notepad, Web and Solitaire windows.
The middle title button maximizes a window; double-clicking the title bar does too.</p>
<h2>Settings</h2>
<p>Pick a wallpaper (a gradient, a solid color, checks, or any picture in the Pictures folder), a window color
scheme, the mouse speed, a 12- or 24-hour clock, and the volume. Settings are kept in
<b>/System/Settings.ini</b>.</p>
<h2>Calculator and Solitaire</h2>
<p>Both are real programs in the Programs folder, with their C source in Programs/Source. Programs can now use
floating point: Kestrel saves each program's FPU registers when it switches between them.</p>
<h2>Sound</h2>
<p>Kestrel plays sound through Intel HD Audio (nearly every PC since 2004) or a Sound Blaster 16 (emulators).
The Media Player plays .wav files; try the Music folder. Without a sound card, Kestrel beeps on the PC speaker.</p>
<h2>Networking</h2>
<p>Drivers for Intel PRO/1000 and I21x, Realtek RTL8111/8168 and RTL8139, and NE2000 cards, plus a TCP/IP stack
written from scratch: ARP, IP, ICMP, UDP, DHCP, DNS and TCP. In a terminal try <b>net</b>,
<b>ping example.com</b> and <b>wget</b>.</p>
<p>What's missing: Wi-Fi, and https (secure) sites on a real PC. Kestrel would need TLS encryption for those.</p>
</body></html>
"""

PAGES = {"home.html": HOME, "guide.html": GUIDE}
