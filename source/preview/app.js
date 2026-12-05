"use strict";

const $ = (selector) => document.querySelector(selector);
const screen = $("#screen");
const dialog = $("#details");
const sections = [
  ["Dashboard", "overview"], ["Game Library", "library"], ["File Manager", "folder"],
  ["Installation Queue", "queue"], ["Storage Analytics", "chart"],
  ["Installation History", "history"], ["Settings", "settings"],
];
const icons = {
  mark: "M4 5h11a5 5 0 0 1 0 10H8 V9 M4 5v14h8 M17 11h3v8h-5",
  overview: "M3 3h7v7H3z M14 3h7v7h-7z M3 14h7v7H3z M14 14h7v7h-7z",
  library: "M4 6h4v13H4z M11 4h4v15h-4z M18 7l4 12",
  folder: "M3 7a2 2 0 0 1 2-2h5l2 3h7a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z",
  queue: "M4 5h16 M4 10h16 M4 15h9 M4 20h9 M17 16l4 2-4 2z",
  chart: "M3 3v18h18 M7 16l4-5 4 2 5-7",
  history: "M3 12a9 9 0 1 1 2 6 M3 5v7h7 M12 7v5l3 2",
  settings: "M4 6h16 M4 12h16 M4 18h16 M8 3v6 M16 9v6 M10 15v6",
  disk: "M5 5h14l2 8v5a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1v-5z M3 13h18 M7 16h1 M17 16h1",
  usb: "M12 21V4 M9 7l3-3 3 3 M12 15l-5-4V8 M12 17l5-4v-2 M5 8h4 M15 9h4v3h-4z",
  arrow: "M4 12h15 M14 7l5 5-5 5",
  file: "M6 3h8l4 4v14H6z M14 3v5h4 M9 13h6 M9 17h6",
  check: "M4 12l5 5L20 6",
  transfer: "M3 7h16 M15 3l4 4-4 4 M21 17H5 M9 13l-4 4 4 4",
};
const icon = (name) => '<svg class="icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="' + icons[name] + '"/></svg>';
const escapeHtml = (value) => String(value ?? "").replace(/[&<>"']/g, (char) => ({
  "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;",
})[char]);
const G = 1000 ** 3;
const M = 1000 ** 2;
const PLAYBACK_RATE = 24;
const pretty = (value) => {
  if (value == null) return "Unavailable";
  const units = ["B", "KB", "MB", "GB", "TB"];
  const index = value > 0 ? Math.min(4, Math.floor(Math.log10(value) / 3)) : 0;
  return (value / 1000 ** index).toFixed(index && value < 100 * 1000 ** index ? 1 : 0) + " " + units[index];
};
const duration = (seconds) => Number.isFinite(seconds)
  ? Math.floor(seconds / 60) + ":" + String(Math.floor(seconds % 60)).padStart(2, "0") : "—";

const demoGames = [
  {id:"PPSA99101", name:"Aster Veil", version:"01.04", size:46.8 * G, source:"Seagate Backup Plus", art:"assets/aster.webp", kind:"PKG candidate"},
  {id:"PPSA99102", name:"Ochre Signal", version:"01.01", size:22.4 * G, source:"Seagate Backup Plus", art:"assets/ochre.webp", kind:"PKG candidate"},
  {id:"PPSA99103", name:"North Arc", version:"02.00", size:38.2 * G, source:"Internal SSD", art:"assets/north.webp", kind:"Game folder"},
  {id:"PPSA99104", name:"Vesper Tide", version:"01.00", size:12.1 * G, source:"Seagate Backup Plus", kind:"Game folder"},
];
const demoVolumes = [
  {name:"Internal SSD", fs:"Console storage", capacity:825 * G, free:284 * G, icon:"disk"},
  {name:"Seagate Backup Plus", fs:"NTFS · read-only", capacity:8000 * G, free:5680 * G, icon:"usb"},
];
const demoFiles = [
  {path:"Seagate Backup Plus/Aster Veil.pkg", bytes:demoGames[0].size},
  {path:"Seagate Backup Plus/Ochre Signal.pkg", bytes:demoGames[1].size},
  {path:"Seagate Backup Plus/Vesper Tide/sce_sys/param.json", bytes:1158},
  {path:"Internal SSD/North Arc/sce_sys/param.json", bytes:1942},
  {path:"Seagate Backup Plus/Readme.txt", bytes:4048},
];
const exampleHistory = {name:"North Arc", size:demoGames[2].size, state:"Example copy complete", time:"Sample record"};
let current = 0;
let source = "sample";
let folderLoad = 0;
let files = [];
let games = [];
let urls = [];
let filePath = "";
let libraryView = "grid";
let filter = "";
let order = "name";
let selected = new Set();
let queue = [];
let history = [];
let timer = null;
let noticeTimeout;

function markStatus(message) {
  $("#notice").textContent = message;
  clearTimeout(noticeTimeout);
  noticeTimeout = setTimeout(() => { $("#notice").textContent = ""; }, 3300);
}
function gameKey(game) { return game.key ?? game.id; }
function allGames() { return source === "sample" ? demoGames : games; }
function allFiles() { return source === "sample" ? demoFiles : files; }
function volumes() { return source === "sample" ? demoVolumes : []; }
function art(game, css = "cover") {
  return '<span class="' + css + ' image-fallback">' +
    (game?.art ? '<img src="' + escapeHtml(game.art) + '" alt="" loading="lazy" decoding="async">' : "") + "</span>";
}
function button(text, action, kind = "secondary", extra = "") {
  return '<button type="button" class="' + kind + '" data-action="' + escapeHtml(action) + '" ' + extra + '>' + text + "</button>";
}
function progress(percent) {
  const safe = Math.round(Math.max(0, Math.min(100, percent)));
  return '<div class="track" role="progressbar" aria-label="Progress" aria-valuenow="' + safe + '"><span style="width:' + safe + '%"></span></div>';
}
function title(name, action = "") {
  return '<div class="page-head"><h1>' + name + '</h1>' + action + '</div>';
}
function heading(name, action = "") {
  return '<div class="section-head"><h2>' + name + '</h2>' + action + '</div>';
}
function empty(text) { return '<p class="empty">' + escapeHtml(text) + '</p>'; }
function displayGame(game) {
  const id = game.id || "Title ID unavailable";
  return escapeHtml(id + " · " + (game.size == null ? game.kind : pretty(game.size)));
}
function driveCard(drive) {
  const used = (1 - drive.free / drive.capacity) * 100;
  return '<article class="drive"><div class="drive-top"><div class="drive-name">' + icon(drive.icon) +
    '<h3>' + escapeHtml(drive.name) + '</h3></div><span class="badge">' + escapeHtml(drive.fs) +
    '</span></div>' + progress(used) + '<div class="drive-meta"><span><strong>' + pretty(drive.free) +
    '</strong> available</span><span>' + pretty(drive.capacity) + ' total</span></div></article>';
}
function summary(symbol, name, subtitle, value = "") {
  return '<div class="summary">' + icon(symbol) + '<div><strong>' + escapeHtml(name) +
    '</strong><small>' + escapeHtml(subtitle) + '</small></div><span class="activity-size">' +
    escapeHtml(value) + '</span></div>';
}
function hero(game, label, actions, details) {
  const background = game?.background ?? game?.art;
  return '<section class="hero">' + (background
    ? '<div class="hero-art" style="background-image:url(&quot;' + escapeHtml(background) + '&quot;)"></div>' : '') +
    '<div class="hero-content"><div class="eyebrow">' + label + '</div><h2>' + escapeHtml(game?.name ?? "No local titles") +
    '</h2><p>' + details + '</p><div class="actions">' + actions + '</div></div></section>';
}
function dashboard() {
  const game = allGames()[0];
  const sample = source === "sample";
  const active = queue.find((item) => item.state === "Copying");
  const activity = active ? summary("transfer", active.game.name, "Sample file copy in progress", Math.round(active.percent) + "%")
    : sample ? summary("check", "North Arc", "Recent sample transfer", "File copy complete")
    : summary("folder", files.length + " local files", "Selected in the browser");
  const action = game ? button("Open library " + icon("arrow"), "section-1", "primary")
    : button("Open local folder " + icon("arrow"), "choose", "primary");
  return title("Dashboard") +
    hero(game, sample ? "Featured in the sample library" : "Local library", action +
      (game && sample ? button("View transfer", "demo") : ""),
      game ? displayGame(game) + ' <span aria-hidden="true">·</span> ' + escapeHtml(game.source)
        : "Choose a folder to review titles and artwork.") +
    '<section class="section">' + heading("Connected storage", button("Storage analytics " + icon("arrow"), "section-4", "text-button")) +
    (sample ? '<div class="drive-grid">' + volumes().map(driveCard).join("") + '</div>'
      : empty("The browser folder picker doesn’t expose drive capacity or filesystem type.")) +
    '</section><section class="section">' + heading("Recent activity", button("View history " + icon("arrow"), "section-5", "text-button")) +
    '<div class="grid2">' + activity +
    summary("library", allGames().length + " titles detected", (sample ? "Sample library" : "Selected local folder") +
      " · " + queue.filter((item) => item.state === "Waiting").length + " waiting") + '</div></section>';
}
function library() {
  const tools = '<div class="tools"><input type="search" id="filter" aria-label="Search game library" placeholder="Search by title or title ID…" value="' + escapeHtml(filter) +
    '"><select id="order" aria-label="Sort library"><option value="name">Name A–Z</option><option value="size"' +
    (order === "size" ? " selected" : "") + '>Largest first</option></select>' +
    button(libraryView === "grid" ? "List view" : "Grid view", "toggle-view") +
    (source === "sample" ? button("Queue selected (" + selected.size + ")", "batch", "secondary", selected.size ? "" : "disabled") : "") + '</div>';
  return title("Game Library", button("Open local folder", "choose")) +
    '<div id="library-art">' + libraryHero(allGames().includes(featured) ? featured : allGames()[0]) + '</div><section class="section">' +
    tools + '<div id="games">' + gameResults() + '</div></section>';
}
function libraryHero(game) {
  return hero(game, "Game library", game ? button("View title details", "featured", "primary") : "", game ? displayGame(game) : "No compatible metadata detected.");
}
function gameResults() {
  const query = filter.toLowerCase();
  const results = allGames().filter((game) => [game.name, game.id].some((value) => value?.toLowerCase().includes(query)));
  results.sort(order === "size" ? (a,b) => (b.size ?? 0) - (a.size ?? 0) || a.name.localeCompare(b.name)
    : (a,b) => a.name.localeCompare(b.name));
  if (!results.length) return empty("No titles match this search.");
  return '<div class="' + (libraryView === "grid" ? "cards" : "row-list") + '">' +
    results.slice(0, 150).map((game) => {
      const index = allGames().indexOf(game);
      const data = ' data-game="' + index + '" aria-pressed="' + selected.has(gameKey(game)) + '"';
      return libraryView === "grid"
        ? button(art(game) + '<h3>' + escapeHtml(game.name) + '</h3><small class="muted">' +
          displayGame(game) + '</small>', "game-" + index, "game-card", data)
        : button(icon("library") + '<div><strong>' + escapeHtml(game.name) + '</strong><small>' +
          displayGame(game) + '</small></div><span>' + escapeHtml(game.source) + '</span>', "game-" + index, "row", data);
    }).join("") + '</div>' + (results.length > 150 ? '<p class="muted">Showing 150 titles. Search to narrow the list.</p>' : "");
}
function fileManager() {
  return title("File Manager", button("Open local folder", "choose")) +
    '<div class="tools">' + button("Parent folder", "up", "secondary", filePath ? "" : "disabled") +
    '<strong class="mono">' + escapeHtml(filePath || "Storage roots") +
    '</strong><input type="search" id="filter" aria-label="Search the directory" placeholder="Search this directory…" value="' + escapeHtml(filter) +
    '"><select id="order" aria-label="Sort files"><option value="name">Name A–Z</option><option value="size"' +
    (order === "size" ? " selected" : "") + '>Largest first</option></select></div><div id="files">' + fileResults() + '</div>';
}
function fileResults() {
  const prefix = filePath ? filePath + "/" : "";
  const rows = new Map();
  for (const file of allFiles()) {
    if (!file.path.startsWith(prefix)) continue;
    const [name, child] = file.path.slice(prefix.length).split("/");
    if (!rows.has(name)) rows.set(name, {file, name, folder: child !== undefined});
  }
  const result = [...rows.values()].filter(({name}) => name.toLowerCase().includes(filter.toLowerCase()));
  result.sort((a,b) => Number(b.folder) - Number(a.folder) ||
    (order === "size" ? (b.folder ? 0 : b.file.bytes - a.file.bytes) : 0) || a.name.localeCompare(b.name));
  return result.length ? '<div class="row-list">' + result.slice(0, 250).map(({file, name, folder}) =>
    button(icon(folder ? "folder" : "file") + '<div><strong>' + escapeHtml(name) + '</strong><small>' +
      (folder ? "Folder" : "Local file") + '</small></div><span>' + (folder ? "" : pretty(file.bytes)) +
      '</span>', folder ? "folder:" + prefix + name : "file:" + file.path, "row")).join("") + '</div>' +
      (result.length > 250 ? '<p class="muted">Showing 250 entries. Search to narrow the list.</p>' : "")
    : empty("No matching entries in this directory.");
}
function queuePage() {
  const active = queue.find((item) => item.state === "Copying") ?? queue.find((item) => item.state === "Complete");
  const total = queue.reduce((sum, item) => item.state === "Canceled" ? sum : sum + item.game.size, 0);
  const processed = queue.reduce((sum,item) => item.state === "Canceled" ? sum : sum + item.game.size * item.percent / 100, 0);
  const waiting = queue.filter((item) => item.state === "Waiting").length;
  return title("Installation Queue", source === "sample" ? button(queue.length ? "Start sample transfer" : "Load transfer example", queue.length ? "start" : "demo", "primary", timer ? "disabled" : "") : "") +
    (source !== "sample" ? empty("Package installation is unavailable in this preview.") :
      '<p class="small">Sample file transfers · ' + PLAYBACK_RATE + '× playback · installation status unavailable</p>' +
      (active ? transferView(active) : "") +
      '<section class="section">' + heading("File transfer queue", '<span class="muted">' + waiting + " waiting · " + pretty(total - processed) + " remaining</span>") +
      (queue.length ? progress(total ? processed / total * 100 : 0) + '<div id="queue-rows">' + queue.map(queueRow).join("") + '</div>' : empty("The sample queue is empty.")) +
      "</section>");
}
function queueRow(item, index) {
  return '<div class="queue-row">' + (item.game.art ? '<img src="' + escapeHtml(item.game.art) + '" alt="">' : icon("file")) +
    '<div><strong>' + escapeHtml(item.game.name) + '</strong><small>' + item.state + ' · ' + pretty(item.game.size) +
    '</small>' + progress(item.percent) + '</div><div class="queue-controls">' +
    (item.state === "Waiting" ? button("↑", "raise-" + index, "", 'aria-label="Move ' + escapeHtml(item.game.name) + ' up"') +
      button("↓", "lower-" + index, "", 'aria-label="Move ' + escapeHtml(item.game.name) + ' down"') +
      button("Remove", "remove-" + index) : "") +
    (item.state === "Copying" ? button("Cancel", "cancel") : "") + '</div></div>';
}
function transferView(item) {
  return '<section class="transfer">' + hero(item.game, "Sample file copy", "", escapeHtml(item.game.source) +
    " → Internal SSD") + '<div class="transfer-grid"><article class="panel transfer-main">' +
    '<div class="ring" style="--percent:' + item.percent + '%"><span>' + Math.round(item.percent) +
    '%</span></div><div><h3>' + item.state + '</h3>' + progress(item.percent) +
    '<p class="small">' + pretty(item.game.size * item.percent / 100) + ' of ' +
    pretty(item.game.size) + ' · ' + pretty(item.game.size * (1 - item.percent / 100)) +
    ' remaining</p><p class="small">' + duration(item.elapsed) + ' elapsed · ' +
    duration(item.eta) + ' estimated</p></div></article><article class="panel transfer-graph"><h3>Sample transfer speed</h3>' +
    '<canvas id="graph" role="img" aria-label="Sample transfer speed over time"></canvas><div class="stats">' +
    '<span>Current <b>' + pretty(item.speed ?? 0) + '/s</b></span><span>Average <b>' +
    pretty(item.average ?? 0) + '/s</b></span><span>Peak <b>' + pretty(item.peak ?? 0) + '/s</b></span></div></article></div></section>';
}
function graph() {
  const canvas = $("#graph");
  if (!canvas) return;
  const item = queue.find((row) => row.state === "Copying") ?? queue.find((row) => row.state === "Complete");
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  const scale = window.devicePixelRatio || 1;
  canvas.width = width * scale;
  canvas.height = height * scale;
  const ctx = canvas.getContext("2d");
  ctx.scale(scale,scale);
  ctx.strokeStyle = "#293c57";
  for (let i = 1; i <= 4; i++) {
    ctx.beginPath(); ctx.moveTo(0, i * height / 5); ctx.lineTo(width, i * height / 5); ctx.stroke();
  }
  const values = item?.samples ?? [];
  if (values.length < 2) return;
  const max = Math.max(...values, 1) * 1.15;
  const points = values.map((value,i) => [width * i / (values.length - 1), height * (.94 - .83 * value / max)]);
  ctx.beginPath();
  for (const [x,y] of points) ctx.lineTo(x,y);
  ctx.strokeStyle = "#78b4ff"; ctx.lineWidth = 2; ctx.stroke();
  ctx.lineTo(width,height); ctx.lineTo(0,height); ctx.closePath();
  const gradient = ctx.createLinearGradient(0,0,0,height);
  gradient.addColorStop(0,"#437ff06f"); gradient.addColorStop(1,"#437ff010");
  ctx.fillStyle = gradient; ctx.fill();
}
function analytics() {
  const list = [...allFiles()].sort((a,b) => b.bytes - a.bytes).slice(0,5);
  return title("Storage Analytics") + '<div class="grid2 analytics">' +
    volumes().map((drive) => {
      const fill = (1 - drive.free / drive.capacity) * 100;
      return '<article class="panel"><div class="ring" style="--percent:' + fill + '%"><span>' + Math.round(fill) +
        '%</span></div><div><h3>' + escapeHtml(drive.name) + '</h3><p class="muted">' +
        pretty(drive.capacity - drive.free) + ' used · ' + pretty(drive.free) +
        ' available</p><p class="eyebrow">' + escapeHtml(drive.fs) + '</p></div></article>';
    }).join("") + '</div>' + (source !== "sample" ? empty("Drive-level metrics aren’t exposed by the browser.") : "") +
    '<section class="section">' + heading("Largest visible files") + '<div class="row-list">' +
    (list.length ? list.map((file) => summary("file", file.path.split("/").pop(), file.path, pretty(file.bytes))).join("") : empty("No files selected.")) +
    '</div></section>';
}
function historyPage() {
  const rows = source === "sample" ? [...history, exampleHistory] : [];
  return title("Installation History") + '<section class="section">' + heading("File transfer history") +
    (rows.length ? '<div class="row-list">' + rows.map((item) => summary(item.state.includes("complete") ? "check" : "transfer",
      item.name, item.state + " · " + item.time, pretty(item.size))).join("") + '</div>' :
      empty("No file transfer records.")) + '</section>';
}
function settings() {
  return title("Settings") + '<div class="settings-grid">' +
    '<section class="panel"><div><h3>Data source</h3><p class="muted">Review the fictional library or inspect a folder you choose.</p></div><div class="actions">' +
    button("Open local folder", "choose", "primary") + button("Use sample data", "sample") + '</div></section>' +
    '<section class="panel"><div><h3>Input</h3><p class="muted">D-pad or arrows navigate. Cross or Enter confirms. Circle or Escape goes back. L1/R1 or Page Up/Page Down switches views. Square or Space selects a focused title.</p></div></section>' +
    '<section class="panel"><div><h3>Desktop preview</h3><p class="muted">Offline design review. Local folders are read-only. Sample transfer figures are simulated.</p></div></section></div>';
}

const pages = [dashboard, library, fileManager, queuePage, analytics, historyPage, settings];
function render(restore = false) {
  const focused = restore ? document.activeElement?.dataset.action : undefined;
  screen.innerHTML = pages[current]();
  $("#navigation").querySelectorAll("button").forEach((nav, i) => {
    if (i === current) nav.setAttribute("aria-current", "page");
    else nav.removeAttribute("aria-current");
  });
  $("#breadcrumb").textContent = current === 0 ? "Overview" : sections[current][0];
  $("#mode-label").textContent = source === "sample" ? "Sample data" : "Local files";
  if (current === 3) graph();
  if (focused) [...screen.querySelectorAll("button")].find((element) => element.dataset.action === focused && !element.disabled)?.focus({preventScroll:true});
}
function section(index, focus = true) {
  if (index !== current) { filter = ""; order = "name"; }
  current = index;
  render();
  window.scrollTo(0,0);
  if (focus) screen.focus();
}
function gameDetails(game) {
  dialog.innerHTML = art(game) + '<h2 id="dialog-title">' + escapeHtml(game.name) + '</h2><p class="muted">' +
    displayGame(game) + ' · ' + escapeHtml(game.version ? "Version " + game.version : "Version unavailable") +
    '</p><p>' + escapeHtml(game.source) + ' · ' + escapeHtml(game.kind) + '</p>' +
    (game.required ? '<p>Required system software ' + escapeHtml(game.required) + '</p>' : "") +
    '<div class="actions">' + (source === "sample" && game.kind === "PKG candidate" ? button("Queue sample copy", "add-" + allGames().indexOf(game), "primary") : "") +
    button("Close", "close") + '</div>';
  dialog.showModal();
}
function addGame(game) {
  if (!game || game.kind !== "PKG candidate" || game.size == null) return false;
  if (queue.some((item) => item.game.id === game.id && item.state !== "Canceled")) return false;
  queue.push({game, state:"Waiting", percent:0});
  return true;
}
function runNext() {
  if (timer) return;
  const item = queue.find((candidate) => candidate.state === "Waiting");
  if (!item) return;
  item.state = "Copying";
  item.samples = [];
  item.started = performance.now();
  item.elapsed = 0;
  item.processed = 0;
  render(true);
  timer = setInterval(() => {
    const elapsed = (performance.now() - item.started) / 1000 * PLAYBACK_RATE;
    const sampleTime = elapsed / PLAYBACK_RATE;
    item.speed = (74 + 18 * Math.sin(sampleTime * 1.6) + 9 * Math.sin(sampleTime * 3.5)) * M;
    item.processed = Math.min(item.game.size, item.processed + item.speed * (elapsed - item.elapsed));
    item.elapsed = elapsed;
    item.percent = item.processed / item.game.size * 100;
    item.samples.push(item.speed);
    if (item.samples.length > 65) item.samples.shift();
    item.average = item.processed / elapsed;
    item.peak = Math.max(item.peak ?? 0,item.speed);
    item.eta = (item.game.size - item.processed) / item.average;
    if (item.percent === 100) finish("Complete");
    else if (current === 3) render(true);
  }, 350);
}
function finish(state) {
  const item = queue.find((value) => value.state === "Copying");
  if (!item) return;
  clearInterval(timer);
  timer = null;
  item.state = state;
  item.speed = 0;
  history.unshift({name:item.game.name,size:item.game.size,state:"Sample file copy " + (state === "Complete" ? "complete" : "canceled"),time:"This session"});
  render(true);
  if (state === "Complete") runNext();
}
function resetSamples() {
  clearInterval(timer);
  timer = null;
  queue = []; history = []; selected.clear(); filePath = ""; filter = "";
}
function cleanupArtwork() {
  urls.forEach((url) => URL.revokeObjectURL(url));
  urls = [];
}
function useSample() {
  folderLoad++;
  cleanupArtwork();
  resetSamples();
  source = "sample";
  files = []; games = [];
  featured = demoGames[0];
  section(0);
}
async function openFiles(picked) {
  if (!picked.length) return;
  const load = ++folderLoad;
  markStatus("Reading local files…");
  cleanupArtwork();
  resetSamples();
  source = "local";
  games = [];
  const selectedFiles = Array.from(picked, (file) => ({path:file.webkitRelativePath || file.name,bytes:file.size,file}));
  files = selectedFiles;
  const byPath = new Map(selectedFiles.map((file) => [file.path, file]));
  const gameFolders = new Set();
  const nextGames = [];
  const nextUrls = [];
  const artworkUrl = (entry) => {
    if (!entry || entry.bytes > 20 * M) return null;
    const url = URL.createObjectURL(entry.file);
    nextUrls.push(url);
    return url;
  };
  for (const file of selectedFiles) {
    if (/\.pkg$/i.test(file.path)) nextGames.push({
      key:file.path, name:file.path.split("/").pop(), size:file.bytes, source:file.path.split("/")[0], kind:"PKG candidate",
    });
    if (!/\/param\.json$/i.test(file.path) || file.bytes > 128 * 1024) continue;
    const parent = file.path.slice(0,file.path.lastIndexOf("/"));
    const root = /\/sce_sys$/i.test(parent) ? parent.slice(0,-8) : parent;
    if (gameFolders.has(root)) continue;
    try {
      const metadata = JSON.parse(await file.file.text());
      const locale = metadata.localizedParameters;
      const name = locale?.[locale?.defaultLanguage]?.titleName ?? metadata.titleName;
      if (typeof name !== "string" && typeof metadata.titleId !== "string") continue;
      gameFolders.add(root);
      const artFile = (filename) => byPath.get(root + "/sce_sys/" + filename) ?? byPath.get(root + "/" + filename);
      nextGames.push({key:root,id:typeof metadata.titleId === "string" ? metadata.titleId : "",
        name:typeof name === "string" ? name : root.split("/").pop(),
        version:typeof metadata.contentVersion === "string" ? metadata.contentVersion : "",
        required:typeof metadata.requiredSystemSoftwareVersion === "string" ? metadata.requiredSystemSoftwareVersion : "",
        size:null,source:root.split("/")[0],kind:"Game folder",
        art:artworkUrl(artFile("icon0.png")),background:artworkUrl(artFile("pic0.png") ?? artFile("pic1.png"))});
    } catch { /* Ignore malformed or unreadable metadata and retain the file in File Manager. */ }
    if (load !== folderLoad) { nextUrls.forEach((url) => URL.revokeObjectURL(url)); return; }
  }
  if (load !== folderLoad) { nextUrls.forEach((url) => URL.revokeObjectURL(url)); return; }
  games = nextGames.sort((a,b) => Number(b.kind === "Game folder") - Number(a.kind === "Game folder") || a.name.localeCompare(b.name));
  featured = games[0];
  urls = nextUrls;
  section(1);
  markStatus(pretty(files.reduce((total,file) => total + file.bytes,0)) + " across " + files.length + " local files");
}
function selectGame(element) {
  if (source !== "sample" || element?.dataset.game === undefined) return;
  const game = allGames()[Number(element.dataset.game)];
  if (!game || game.kind !== "PKG candidate") return;
  const key = gameKey(game);
  if (selected.has(key)) selected.delete(key);
  else selected.add(key);
  render(true);
}
function act(action) {
  if (action.startsWith("section-")) return section(Number(action.slice(8)));
  if (action.startsWith("game-")) return gameDetails(allGames()[Number(action.slice(5))]);
  if (action.startsWith("folder:")) { filePath = action.slice(7); filter = ""; return render(); }
  if (action.startsWith("file:")) {
    const file = allFiles().find((item) => item.path === action.slice(5));
    if (!file) return;
    dialog.innerHTML = '<h2 id="dialog-title">' + escapeHtml(file.path.split("/").pop()) + '</h2><p>' +
      escapeHtml(file.path) + '</p><p>' + pretty(file.bytes) + '</p>' + button("Close", "close");
    return dialog.showModal();
  }
  if (/^(remove|raise|lower|add)-\d+$/.test(action)) {
    const [command, position] = action.split("-");
    const index = Number(position);
    if (command === "add") {
      dialog.close();
      markStatus(addGame(allGames()[index]) ? "Sample copy queued" : "Already in the queue");
    } else if (queue[index]?.state === "Waiting") {
      if (command === "remove") queue.splice(index,1);
      else {
        const target = index + (command === "raise" ? -1 : 1);
        if (queue[target]?.state === "Waiting") [queue[index],queue[target]] = [queue[target],queue[index]];
      }
    }
    return render(true);
  }
  switch (action) {
    case "choose": $("#folder").click(); break;
    case "sample": useSample(); break;
    case "demo": addGame(demoGames[0]); addGame(demoGames[1]); section(3); runNext(); break;
    case "start": runNext(); break;
    case "cancel": finish("Canceled"); break;
    case "close": dialog.close(); break;
    case "featured": {
      const game = allGames().includes(featured) ? featured : allGames()[0];
      if (game) gameDetails(game);
      break;
    }
    case "toggle-view": libraryView = libraryView === "grid" ? "list" : "grid"; render(true); break;
    case "batch":
      for (const game of allGames()) if (selected.has(gameKey(game))) addGame(game);
      selected.clear(); section(3); break;
    case "up": filePath = filePath.split("/").slice(0,-1).join("/"); filter = ""; render(); break;
  }
}
function directional(dx,dy) {
  const scope = dialog.open ? dialog : document;
  const candidates = [...scope.querySelectorAll("button:not(:disabled),input:not([hidden]),select")].filter((node) => node.offsetWidth > 0);
  const from = document.activeElement;
  if (!candidates.includes(from)) {
    (dialog.open ? candidates[0] : screen.querySelector("button:not(:disabled),input,select") ?? candidates[0])?.focus();
    return;
  }
  const center = (node) => {
    const rect = node.getBoundingClientRect();
    return [rect.x + rect.width / 2,rect.y + rect.height / 2];
  };
  const [x,y] = center(from);
  let nearest, best = Infinity;
  for (const candidate of candidates) {
    if (candidate === from) continue;
    const [a,b] = center(candidate);
    const parallel = dx ? (a-x)*dx : (b-y)*dy;
    const across = dx ? Math.abs(b-y) : Math.abs(a-x);
    const score = parallel + across * 3;
    if (parallel > 4 && score < best) { best = score; nearest = candidate; }
  }
  nearest?.focus();
}
function back() {
  if (dialog.open) dialog.close();
  else if (current === 2 && filePath) act("up");
  else section(0);
}
let featured = demoGames[0];
$("#brand-mark").innerHTML = icon("mark");
$("#navigation").innerHTML = sections.map(([label, symbol],index) =>
  button(icon(symbol) + escapeHtml(label), "section-" + index, "")).join("");
$("#settings-preview").addEventListener("click", () => section(6));
$("#folder").addEventListener("change", (event) => { openFiles(event.target.files); event.target.value = ""; });
document.addEventListener("click", (event) => {
  const control = event.target.closest("[data-action]");
  if (control) act(control.dataset.action);
});
screen.addEventListener("focusin", (event) => {
  if (current !== 1 || event.target.dataset.game === undefined) return;
  const game = allGames()[Number(event.target.dataset.game)];
  if (game && featured !== game) {
    featured = game;
    $("#library-art").innerHTML = libraryHero(game);
  }
});
screen.addEventListener("input", (event) => {
  if (event.target.id === "filter") filter = event.target.value;
  else if (event.target.id === "order") order = event.target.value;
  else return;
  if (current === 1) $("#games").innerHTML = gameResults();
  if (current === 2) $("#files").innerHTML = fileResults();
});
document.addEventListener("keydown", (event) => {
  if (event.key === "Escape") { event.preventDefault(); back(); return; }
  if (["INPUT","SELECT"].includes(document.activeElement?.tagName)) return;
  const directions = {ArrowLeft:[-1,0],ArrowRight:[1,0],ArrowUp:[0,-1],ArrowDown:[0,1]};
  if (directions[event.key]) { event.preventDefault(); directional(...directions[event.key]); }
  else if (!dialog.open && ["PageUp","PageDown"].includes(event.key)) {
    event.preventDefault();
    section((current + (event.key === "PageUp" ? 6 : 1)) % 7);
  } else if (event.code === "Space" && document.activeElement?.dataset.game !== undefined) {
    event.preventDefault(); selectGame(document.activeElement);
  }
});
let previous = [];
let previousAxis = "";
function gamepad() {
  const pad = [...(navigator.getGamepads?.() ?? [])].find((game) => game?.mapping === "standard");
  if (pad) {
    const actions = {0:() => document.activeElement?.click(),1:back,2:() => selectGame(document.activeElement),
      4:() => !dialog.open && section((current + 6) % 7),5:() => !dialog.open && section((current + 1) % 7),
      12:() => directional(0,-1),13:() => directional(0,1),14:() => directional(-1,0),15:() => directional(1,0)};
    for (const [index,action] of Object.entries(actions))
      if (pad.buttons[index]?.pressed && !previous[index]) action();
    previous = pad.buttons.map((value) => value.pressed);
    const [x,y] = pad.axes;
    const axis = Math.max(Math.abs(x),Math.abs(y)) < .55 ? "" : Math.abs(x)>Math.abs(y) ? (x>0?"r":"l") : (y>0?"d":"u");
    if (axis && axis !== previousAxis) directional(axis==="r"?1:axis==="l"?-1:0,axis==="d"?1:axis==="u"?-1:0);
    previousAxis = axis;
  } else { previous = []; previousAxis = ""; }
  requestAnimationFrame(gamepad);
}
window.addEventListener("resize", graph);
requestAnimationFrame(gamepad);
render();
