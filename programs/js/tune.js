// tune.js - plays a little tune with playNote(note, milliseconds, wave, volume, delay).
// Notes are names like "C4" (middle C), "F#5" or "Bb3", or a number of Hz.

const tune = [
    ["E5", 1], ["D5", 1], ["C5", 1], ["D5", 1], ["E5", 1], ["E5", 1], ["E5", 2],
    ["D5", 1], ["D5", 1], ["D5", 2], ["E5", 1], ["G5", 1], ["G5", 2],
    ["E5", 1], ["D5", 1], ["C5", 1], ["D5", 1], ["E5", 1], ["E5", 1], ["E5", 1], ["E5", 1],
    ["D5", 1], ["D5", 1], ["E5", 1], ["D5", 1], ["C5", 4],
];
const beat = 240;
let t = 0;
for (const [note, beats] of tune) {
    playNote(note, beats * beat - 30, "triangle", 60, t);
    playNote(note.replace(/\d/, d => d - 2), beats * beat - 30, "sine", 30, t);   // the same note, two octaves down
    t += beats * beat;
}
print("Playing \"Mary Had a Little Lamb\" (" + (t / 1000).toFixed(1) + " seconds)...");
setTimeout(() => print("Done!"), t);
