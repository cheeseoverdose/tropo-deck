// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// The companion page's script (main/companion.html) run against the state the radio really produces
// (host/test_companion writes it), with a stand-in for the browser: every id the script asks for exists in the
// page, drawing the state throws nothing, what stations sent lands as text, and the buttons send what they should.
// Usage: node test_page.js ../main/companion.html state.json
"use strict";
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const state = JSON.parse(fs.readFileSync(process.argv[3], "utf8"));
const cwState = JSON.parse(fs.readFileSync(process.argv[4], "utf8"));
let checks = 0, fails = 0;
function check(ok, what) { checks++; if (!ok) { fails++; console.log("  FAIL " + what); } }

const script = html.slice(html.indexOf("<script>") + 8, html.lastIndexOf("</script>"));
const ids = new Set([...html.matchAll(/\bid="([^"]+)"/g)].map((m) => m[1]));
const asked = new Set([...script.matchAll(/\$\("([^"]+)"\)/g)].map((m) => m[1]));
check([...asked].every((i) => ids.has(i)), "every element the script asks for is in the page: " +
  [...asked].filter((i) => !ids.has(i)).join(" "));
check(!/innerHTML|outerHTML|insertAdjacentHTML|document\.write/.test(script), "nothing is ever put on the page as markup");
check(!/https?:\/\//.test(html.replace(/http:\/\/www\.w3\.org[^"]*/g, "")), "the page asks nothing of the internet");

// ---- A stand-in browser ---------------------------------------------------------------------------------------------
function node(tag) {
  const n = { tag, children: [], className: "", hidden: false, disabled: false, dataset: {}, style: {}, files: [], _text: "",
    _value: "",
    appendChild(c) { this.children.push(c); return c; },
    focus() {},
    click() { return this.onclick && this.onclick(); },
    get textContent() { return this._text + this.children.map((c) => c.textContent).join(" "); },
    set textContent(v) { this._text = String(v); this.children = []; },
    get options() { return this.children; },
    get value() { return this._value; },
    set value(v) { this._value = String(v); if (v === "" && this.files.length) this.files = []; },	// as a file input does
  };
  return n;
}
const els = {};
for (const i of ids) els[i] = node("div");
const sent = [], gets = [], sounds = [], later = [];
let cwAnswer = () => JSON.parse(JSON.stringify(cwState));
// A sound clock that only notes what it is told to play
class FakeAudio {
  constructor() { this.currentTime = 100; this.destination = {}; }
  createOscillator() { return { frequency: { value: 0 }, connect() {}, start() {} }; }
  createGain() {
    const hz = sounds.length === 0 ? "heard" : "ours", log = [];
    sounds.push({ hz, log });
    return { connect() {}, gain: { value: 0, setValueAtTime: (v, t) => log.push(["set", v, t]), linearRampToValueAtTime: (v, t) => log.push(["ramp", v, t]) } };
  }
}
let answer = () => ({ ok: true });
const photoState = process.argv[5] ? JSON.parse(fs.readFileSync(process.argv[5], "utf8")) : null;
let photoAnswer = () => JSON.parse(JSON.stringify(photoState));
const sandbox = {
  document: { getElementById: (i) => els[i], createElement: (t) => node(t), title: "" },
  location: { href: "" },
  fetch: async (path, opt) => {
    if (opt && opt.method === "POST") {
      sent.push({ path, body: opt.body, headers: opt.headers });
      const a = answer(path);
      return { ok: a.ok, json: async () => a };
    }
    gets.push(path);
    if (path.startsWith("/api/cw")) return { ok: true, json: async () => cwAnswer(path) };
    if (path.startsWith("/api/app/photos")) return { ok: true, json: async () => photoAnswer(path) };
    return { ok: true, json: async () => JSON.parse(JSON.stringify(state)) };
  },
  setTimeout: (f, ms) => { later.push({ f, ms }); return 0; }, clearTimeout: () => {}, confirm: () => true, alert: () => {}, Date, Math, String, JSON, Error,
  encodeURIComponent, console, AudioContext: FakeAudio,
};
const run = new Function(...Object.keys(sandbox), script + "\nreturn { refresh, draw, target, fits, getSt: () => st, cwPoll, getCw: () => cw, safeName };");
const page = run(...Object.values(sandbox));
const tick = () => new Promise((r) => setImmediate(r));

(async () => {
  await tick(); await tick(); await tick();
  const st = page.getSt();
  check(st && st.stations.length > 0, "the state arrived");
  check(sent.length === 1 && /^\/api\/app\/time\?ms=\d{13}$/.test(sent[0].path) && sent[0].headers["X-Tropo"] === "1" && sent.every((x) => x.headers["X-Tropo"] === "1"),
    "the phone's clock is offered once, as the radio's own page");
  check(els.title.textContent.includes(st.app) && els.title.textContent.includes(st.call), "the title names the radio");
  check(els.radio.textContent.includes(st.radio.mhz), "the radio's line has its frequency");
  check(els.to.children.length === st.stations.length + 1, "every station heard is offered, and typing one");
  check(els.jobs.children.length === st.jobs.length && st.jobs.length > 0, "every send is drawn");
  check(els.jobs.textContent.includes(st.jobs[0].name) && els.jobs.textContent.includes("on the air"), "... with its name and air time");
  check(els.msgs.children.length === st.messages.length, "every message is drawn");
  const odd = st.messages.find((m) => m.text.includes('"'));
  check(odd && els.msgs.textContent.includes(odd.text), "a message with quotes in it is shown as its text");
  check(els.inbox.children.length === st.inbox.length && els.inbox.textContent.includes(st.inbox[0].name), "every file received is listed");
  check(els.setcard.hidden === !st.settings, "the settings link only where there is a settings page");

  // a station picked: what fits is said, and a file too big is refused before it is handed over
  const s0 = st.stations[0];
  els.to.value = s0.call;
  els.to.onchange();
  check(page.target() === s0.call && els.tonote.textContent.includes("files up to"), "a station picked: what fits is said");
  els.file.files = [{ name: "big.bin", size: s0.fits + 1 }];
  els.file.onchange();
  check(els.sendfile.disabled && els.filesay.textContent.includes("too big"), "a file too big for it can't be sent");
  els.file.files = [{ name: "Hut at dusk.jpg", size: Math.min(900, s0.fits) }];
  els.file.onchange();
  check(!els.sendfile.disabled, "one that fits can");
  sent.length = 0;
  await els.sendfile.click();
  await tick();
  check(sent.length === 1 && sent[0].path === "/api/app/file?to=" + encodeURIComponent(s0.call) + "&name=Hut_at_dusk.jpg" &&
    sent[0].body.name === "Hut at dusk.jpg", "the file goes to the radio with the station and its name");
  await tick(); await tick();
  check(els.filesay.textContent.includes("The radio has it") && els.file.files.length === 0 && els.sendfile.disabled,
    "... the page says so, and still does after the next look at the radio");

  // a name the address couldn't carry as it is: made plain and short here, as the radio would keep it
  check(page.safeName("C:\\pics\\Hut at dusk.jpg") === "Hut_at_dusk.jpg" && page.safeName("..hidden") === "hidden" &&
    page.safeName("") === "file" && page.safeName("a/b/c.txt") === "c.txt", "a name without its path, plain, never hidden or empty");
  const long = "\u5c71\u5c0f\u5c4b".repeat(40) + " " + "x".repeat(80) + ".jpeg";
  check(page.safeName(long).length === 60 && page.safeName(long).endsWith(".jpeg") && /^[\x21-\x7E]+$/.test(page.safeName(long)),
    "a long name in another script: 60 plain characters, its ending kept");
  els.file.files = [{ name: long, size: 500 }];
  els.file.onchange();
  sent.length = 0;
  await els.sendfile.click();
  await tick();
  check(sent.length === 1 && sent[0].path.length < 120 && sent[0].path.endsWith(".jpeg"), "... so the request's address stays short");

  // the radio's own refusal is shown
  els.file.files = [{ name: "a.bin", size: 10 }];
  els.file.onchange();
  answer = () => ({ ok: false, error: "Three files are going already" });
  await els.sendfile.click();
  await tick();
  await tick(); await tick();
  check(els.filesay.textContent === "Three files are going already" && els.filesay.className.includes("err"),
    "a refusal is shown in the radio's words, and stays");
  answer = () => ({ ok: true });
  els.file.onchange();
  check(els.filesay.textContent.includes("10 B to"), "... until another file is picked");

  // a callsign typed
  els.to.value = "+";
  els.to.onchange();
  els.other.value = " zl4zzz-9 ";
  els.other.oninput();
  check(page.target() === "ZL4ZZZ-9" && page.fits("ZL4ZZZ-9") === st.fits_unknown && els.tonote.textContent.includes("Not heard yet"),
    "a callsign typed: trimmed, in capitals, reckoned as a station not heard");

  // a message
  els.text.value = "x".repeat(st.limits.text + 1);
  els.text.oninput();
  check(els.sendmsg.disabled && els.count.className === "err", "a message one character too long can't be sent");
  els.text.value = "On the ridge, tea at 4";
  els.text.oninput();
  check(!els.sendmsg.disabled && els.count.textContent === "22 / " + st.limits.text, "one that fits can, with its count");
  sent.length = 0;
  await els.sendmsg.click();
  await tick();
  check(sent.length === 1 && sent[0].path === "/api/app/msg?to=ZL4ZZZ-9" && sent[0].body === "On the ridge, tea at 4" &&
    els.text.value === "", "it goes as the page's text, and the box is cleared");

  // stopping a send, deleting a file
  const going = st.jobs.findIndex((j) => j.going);
  if (going >= 0) {
    sent.length = 0;
    const stop = els.jobs.children[going].children.at(-1).children[0];
    await stop.click();
    check(sent.length === 1 && sent[0].path === "/api/app/cancel?id=" + st.jobs[going].id, "Stop asks the radio to stop that send");
  }
  sent.length = 0;
  const del = els.inbox.children[0].children.at(-1).children[1];
  await del.click();
  await tick();
  check(sent.length === 1 && sent[0].path === "/api/app/delete?name=" + encodeURIComponent(st.inbox[0].name), "Delete names the file");
  const get = els.inbox.children[0].children.at(-1).children[0];
  get.click();
  check(sandbox.location.href === "/api/app/get?name=" + encodeURIComponent(st.inbox[0].name), "Save fetches it by name");

  // ---- WSPR -----------------------------------------------------------------------------------------------------
  check(!els.wsprcard.hidden && els.wsprnote.textContent.includes(st.wspr.mhz) && els["w-audio"].value === String(st.wspr.audio),
    "the WSPR card shows the beacon's frequency and settings");
  els["w-drift"].value = "-12";
  els["w-drift"].oninput();
  sent.length = 0;
  await els["w-save"].click();
  await tick();
  check(sent.length === 1 && sent[0].path.startsWith("/api/wspr?every=") && sent[0].path.includes("&drift=-12&"), "Save sends every WSPR setting");
  sent.length = 0;
  await els["w-once"].click();
  check(sent.length === 1 && sent[0].path === "/api/wspr/once", "Send one asks for one");

  // ---- CW: the radio's key events played on the sound's clock ----------------------------------------------------
  check(gets.some((p) => p === "/api/cw?since=4294967295"), "the first look at CW asks for no old keying");
  check(!els.cwcard.hidden && page.getCw().on && !els.cwbox.hidden && els["cw-heard"].textContent === (cwState.heard || "nothing yet") &&
    cwState.keyed.length > 5 && els["cw-keyed"].textContent === cwState.keyed, "the CW card shows what the radio heard and keyed");
  check(els["c-mhz"].value === "432.400" && els["c-wpm"].value === String(cwState.wpm), "... and its settings, the frequency to the kilohertz");
  els["cw-sound"].click();
  check(sounds.length === 2 && els["cw-sound"].disabled, "Sound starts two tones, silent until keyed");
  // three events arrive: heard down at 1000 ms, up at 1180; ours down at 1300. The radio's clock says 1400
  const seq0 = page.getCw().seq;
  cwAnswer = (path) => Object.assign(JSON.parse(JSON.stringify(cwState)), { now: 1400, seq: seq0 + 3,
    events: [[seq0 + 1, 1000, 1, 0], [seq0 + 2, 1180, 0, 0], [seq0 + 3, 1300, 1, 1]] });
  gets.length = 0;
  await page.cwPoll();
  check(gets[0] === "/api/cw?since=" + seq0, "the next look asks for what came after the last it had");
  const h = sounds[0].log, o = sounds[1].log;
  check(h.length === 4 && Math.abs(h[0][2] - (100 + 0.5 - 0.4)) < 1e-6 && h[0][1] === 0 && h[1][1] === 0.25,
    "a key-down heard 0.4 s ago plays 0.1 s from now: half a second behind the radio");
  check(Math.abs((h[2][2] - h[0][2]) - 0.18) < 1e-6 && h[3][1] === 0, "its key-up follows 180 ms later: the sender's own timing");
  check(o.length === 2 && Math.abs(o[0][2] - (100 + 0.5 - 0.1)) < 1e-6, "this radio's own keying plays on the other tone");
  check(page.getCw().seq === seq0 + 3, "and the page remembers where it got to");
  // text to key, CW mode off
  els["cw-text"].value = " cq de zl1abc ";
  els["cw-text"].oninput();
  sent.length = 0;
  await els["cw-send"].click();
  check(sent.length === 1 && sent[0].path === "/api/cw/send" && sent[0].body === "cq de zl1abc" && els["cw-text"].value === "", "text to key goes to the radio");
  sent.length = 0;
  await els["cw-on"].click();
  check(sent.length === 1 && sent[0].path === "/api/cw/on?on=0", "the button turns CW mode off when it is on");
  els["c-wpm"].value = "22";
  els["c-wpm"].oninput();
  sent.length = 0;
  await els["cw-save"].click();
  check(sent.length === 1 && sent[0].path === "/api/cw/set?wpm=22&mhz=432.400&power=" + cwState.power + "&over=" + cwState.over, "Save sends CW's settings");

  // ---- The photos, on a radio that has a camera ------------------------------------------------------------------
  check(els.photocard.hidden && !gets.some((p) => p.includes("photo")), "a radio without a camera has no photos card, and isn't asked");
  if (photoState) {
    const nice = photoState.photos.find((p) => p.lat !== undefined && !p.in), came = photoState.photos.find((p) => p.in);
    state.photos = photoState.total;
    gets.length = 0;
    await page.refresh();
    await tick(); await tick(); await tick();
    check(!els.photocard.hidden && gets.includes("/api/app/photos?from=0") && els.pics.children.length === photoState.photos.length,
      "with one, every photo is there");
    const at = (p) => els.pics.children[photoState.photos.indexOf(p)];
    const url = (p) => "/api/app/photo?name=" + encodeURIComponent(p.name) + "&in=" + (p.in ? 1 : 0) + "&v=" + p.size + "." + p.turn;
    check(at(nice).children[0].tag === "img" && at(nice).children[0].src === url(nice) + "&small=1",
      "... as its small copy");
    check(at(came).textContent.includes(came.who), "one that came says whose it is");
    const broken = photoState.photos.find((p) => p.ok === false);
    check(broken && at(broken).children.every((c) => c.tag !== "img") && at(broken).textContent.includes(broken.name),
      "one that can't be shown is its name");
    at(nice).click();
    check(!els.photo.hidden && els.photo.children[0].src === url(nice) &&
      els.photo.textContent.includes("-39.20100, 175.56000") && els.photo.textContent.includes("2026"), "tapped, it is big, with when and where");
    const acts = els.photo.children.at(-1).children;
    acts[0].click();
    check(sandbox.location.href === url(nice) + "&save=1", "Save fetches the file");
    sent.length = 0;
    const left = Object.assign(JSON.parse(JSON.stringify(photoState)), { total: photoState.total - 1 });
    left.photos = left.photos.filter((p) => p.name !== nice.name);
    photoAnswer = () => left;
    await acts[1].click();
    await tick(); await tick(); await tick();
    check(sent.length === 1 && sent[0].path === "/api/app/photo/delete?name=" + encodeURIComponent(nice.name) + "&in=0" &&
      sent[0].headers["X-Tropo"] === "1" && els.photo.hidden && els.pics.children.length === left.photos.length, "Delete takes it off the radio and the page");
    // one that came a moment ago, which the radio hasn't looked into yet
    left.total++;
    left.photos.unshift({ name: "new.jpg", in: true, when: 0, size: 0, w: 0, h: 0, ok: null, small: false, turn: 0, who: "" });
    state.photos = left.total;
    later.length = 0;
    await page.refresh();
    await tick(); await tick(); await tick();
    const again = later.find((t) => t.ms === 1000);
    check(els.pics.children.length === left.photos.length && els.pics.children[0].children.every((c) => c.tag !== "img") && again,
      "one not looked into yet has no picture, and is asked for again");
    Object.assign(left.photos[0], { ok: true, size: 900, w: 640, h: 480, who: "ZL2TDK-7" });
    later.length = 0;
    await again.f();
    await tick(); await tick(); await tick();
    check(els.pics.children[0].children[0].src === url(left.photos[0]) + "&small=1" && !later.some((t) => t.ms === 1000),
      "... until it is there");
    state.photos = 40;
    photoAnswer = (path) => ({ total: 40, from: +path.split("=")[1], photos: Array.from({ length: Math.min(24, 40 - +path.split("=")[1]) },
      (_, i) => ({ name: "<b>" + i, in: false, when: 0, size: 5, w: 1, h: 1, ok: true, small: true, turn: 1, who: "" })) });
    await page.refresh();
    await tick(); await tick(); await tick();
    check(els.pics.children.length === 24 && !els.more.hidden && els.pics.children[0].children[0].style.transform.startsWith("rotate(90deg)"),
      "24 at a time, each the right way up");
    await els.more.click();
    await tick(); await tick(); await tick();
    check(els.pics.children.length === 40 && els.more.hidden, "and the rest when they are asked for");
  }

  // ---- Satellites, on a radio that works out when they pass ------------------------------------------------------
  delete state.photos;
  delete state.sats;
  await page.refresh();
  await tick();
  check(els.satcard.hidden, "a radio that knows no satellites has no card for them");
  state.sats = { sets: 0, newest: 0 };
  await page.refresh();
  await tick();
  check(!els.satcard.hidden && els.satnote.textContent.includes("no elements yet") && els.satsend.disabled, "one without elements says so");
  state.sats = { sets: 95, newest: Math.floor(Date.now() / 1000) - 5 * 86400 };
  await page.refresh();
  await tick();
  check(els.satnote.textContent.includes("95 satellites") && els.satnote.textContent.includes("5 days ago"), "how many it has, and how old they are");
  els.sattext.value = "ISS\n1 25544U\n2 25544\n";
  els.sattext.oninput();
  check(!els.satsend.disabled, "with a text there is something to send");
  sent.length = 0;
  answer = () => ({ ok: true, sets: 1, changed: 1, left: 0 });
  await els.satsend.click();
  await tick();
  check(sent.length === 1 && sent[0].path === "/api/app/sats" && sent[0].headers["X-Tropo"] === "1" && sent[0].body === "ISS\n1 25544U\n2 25544\n" &&
    els.satsay.textContent.includes("1 satellite, 1 with newer") && els.sattext.value === "" && els.satsend.disabled, "it goes to the radio, which says what it had of it");
  const kepsFile = { name: "daily-bulletin.txt", size: 20000 };
  els.satfile.files = [kepsFile];
  els.satfile.onchange();
  sent.length = 0;
  answer = () => ({ ok: false, error: "There are no elements in that" });
  await els.satsend.click();
  await tick();
  check(sent.length === 1 && sent[0].body === kepsFile && els.satsay.textContent === "There are no elements in that" && els.satsay.className.includes("err") &&
    els.satfile.files.length === 1 && !els.satsend.disabled, "a file goes as it is; what is wrong with it is said, and it can be sent again");
  answer = () => ({ ok: true });

  console.log("page: " + checks + " checks, " + fails + " failed");
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log("  FAIL the page's script threw: " + e.stack); process.exit(1); });
