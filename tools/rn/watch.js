// ===========================================================================
// Phase 6 — model watcher. `typed-native <app root> --watch` (or `npm run
// typed-native:watch` in an app) keeps the generated C++/Kotlin/Swift/TS in
// sync while you edit:
//
//   - On start, checks the source checksums (generate.js --verify) and
//     regenerates right away if anything is out of sync.
//   - Watches (chokidar) the app's models and typed specs, the model files it
//     copies in (typedNative.copy), its package.json, and the generator's own
//     sources, and regenerates on every change (debounced, never two at once).
//   - Logs what changed and how long detection-to-done took; a TypeScript
//     error is printed and the watcher keeps running.
// ===========================================================================
'use strict';
const fs = require('fs');
const path = require('path');
const gen = require('./generate');

const DEBOUNCE_MS = 100;

function loadChokidar() {
  try {
    return require('chokidar');
  } catch {
    throw new gen.TypedNativeError(`--watch needs chokidar: run \`npm install\` in ${gen.perfRoot}`);
  }
}

const time = () => new Date().toLocaleTimeString();

function watch(root) {
  const chokidar = loadChokidar();
  const {cfg} = gen.readPackage(root);
  const at = p => path.join(root, p);
  const copyTargets = new Set(cfg.copy.flatMap(c => c.files.map(f => path.resolve(root, c.to, f))));
  const targets = [
    at(cfg.models),
    at(cfg.specs),
    at('package.json'),
    ...cfg.copy.flatMap(c => c.files.map(f => path.resolve(root, c.from, f))),
    path.join(gen.perfRoot, 'cpp', 'src'),
    path.join(gen.perfRoot, 'cpp', 'include', 'generator'),
  ];
  const isSource = f => /\.tsx?$/.test(f) || f.endsWith('package.json') || /\.(cpp|hpp|h)$/.test(f);
  const shown = f => path.relative(root, f) || f;

  let lastPackageJson = fs.readFileSync(at('package.json'), 'utf8');
  let pending = new Map(); // file -> first event time (ms)
  let timer = null;
  let running = false;

  function run(reason, startedAt) {
    running = true;
    try {
      const r = gen.regenerate(root);
      lastPackageJson = fs.readFileSync(at('package.json'), 'utf8');
      const ms = Math.round(performance.now() - startedAt);
      console.log(`[${time()}] ${reason}: ${r.changed} file(s) updated in ${ms} ms`);
    } catch (e) {
      if (!(e instanceof gen.TypedNativeError)) throw e;
      console.error(`[${time()}] ${reason}: ${e.message} — fix it and save again (still watching)`);
    } finally {
      running = false;
    }
    if (pending.size) schedule();
  }

  function schedule() {
    clearTimeout(timer);
    timer = setTimeout(() => {
      if (running) return; // run() reschedules when done
      const files = [...pending.keys()];
      const startedAt = Math.min(...pending.values());
      pending = new Map();
      const names = files.slice(0, 3).map(shown).join(', ') + (files.length > 3 ? `, +${files.length - 3} more` : '');
      run(`changed ${names}`, startedAt);
    }, DEBOUNCE_MS);
  }

  function onEvent(file) {
    if (!isSource(file) || copyTargets.has(path.resolve(file))) return; // our own copies
    if (path.resolve(file) === path.resolve(at('package.json'))) {
      // generate.js itself writes package.json (module providers): skip that echo
      const now = fs.existsSync(file) ? fs.readFileSync(file, 'utf8') : '';
      if (now === lastPackageJson) return;
      lastPackageJson = now;
    }
    if (!pending.has(file)) pending.set(file, performance.now());
    schedule();
  }

  // start: only regenerate when the checksums say something is out of sync
  const {stale, checked} = gen.verifySources(root);
  if (stale.length || checked === 0)
    run(checked === 0 ? 'nothing generated yet' : `${stale.length} file(s) out of sync on start`, performance.now());
  else console.log(`[${time()}] ${checked} generated file(s) match their TypeScript sources`);

  const watcher = chokidar.watch(targets, {ignoreInitial: true, ignored: f => /(^|[/\\])(node_modules|\.git)([/\\]|$)/.test(f)});
  watcher.on('add', onEvent).on('change', onEvent).on('unlink', onEvent);
  watcher.on('error', e => console.error(`[${time()}] watch error: ${e.message}`));
  watcher.on('ready', () =>
    console.log(`[${time()}] watching ${[cfg.models, cfg.specs].join(', ')}${cfg.copy.length ? ' + copied models' : ''} and the generator (Ctrl-C to stop)`));
  return watcher;
}

module.exports = {watch};
