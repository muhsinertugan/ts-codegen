#!/usr/bin/env node
// ===========================================================================
// typed-native generator for a React Native app or library.
//
//   typed-native <app root>            regenerate (only changed files are written)
//   typed-native <app root> --watch    regenerate whenever a model, spec or the
//                                      generator changes (watch.js, chokidar)
//   typed-native <app root> --verify   fast sync check: exit 1 if a generated file's
//                                      TS sources changed since it was generated
//                                      (source checksums; builds and generates nothing)
//   typed-native <app root> --check    full CI drift check: regenerate into a copy and
//                                      exit 1 if anything is missing, stale or edited
//   (typed-native is this file: the package's bin, or `node tools/rn/generate.js`)
//
// Reads `typedNative` from the app's package.json (all keys optional):
//   models     dir of TS model files            (default "src/native-models")
//   specs      dir of typed TurboModule specs   (default "typed-specs")
//   wrappers   dir for the typed TS modules     (default "src/turbo")
//   native     dir for generated C++/ObjC++     (default "native/generated")
//   copy       [{ from, files, to }]: model files kept elsewhere, copied in first
//   kotlin     { package, out }  Kotlin models + adapters (out default "native/generated/kotlin")
//   swift      { prefix, out }   Swift models + adapters  (out default "native/generated/swift")
//   platformModules  { "<Native...>": "<ObjC module class>" }: specs implemented in
//              Kotlin/Swift (they get a Kotlin interface + Swift protocol/bridge
//              instead of a C++ base class)
// and runs codegen_cli on every .ts file in `models` and `specs`, producing:
//   <native>/models/      <model>.hpp + <model>.bridging.hpp
//   <native>/modules/     <Native...>.typed.h, <Native...>Provider.mm, typed_modules.h (C++ modules)
//   <native>/{json,support,bridging}/ + <native>/../third_party/nlohmann  runtime headers
//   <kotlin.out>/, <swift.out>/   Kotlin / Swift models, runtime, platform module adapters
//   codegenConfig.jsSrcsDir/<Native...>.ts   the loose specs RN's codegen reads
//   <wrappers>/<Name>.ts                     the typed modules for app code
// and makes sure codegenConfig.ios.modulesProvider lists every module.
//
// Gradle (typed-native.gradle) and CocoaPods (typed_native.rb) run this
// automatically before React Native's own codegen.
// ===========================================================================
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const {execFileSync} = require('child_process');

const GENERATED_MARK = 'by codegen_cli';
const perfRoot = path.resolve(__dirname, '..', '..');
const args = process.argv.slice(2);
const check = args.includes('--check');
const appRoot = path.resolve(args.find(a => !a.startsWith('--')) || process.cwd());

// Thrown for expected failures (bad config, generator errors already printed
// by codegen_cli); the CLI prints the message and exits 1, the watcher keeps going.
class TypedNativeError extends Error {}
function fail(message) {
  throw new TypedNativeError(message);
}

function readPackage(root) {
  const pkg = JSON.parse(fs.readFileSync(path.join(root, 'package.json'), 'utf8'));
  if (!pkg.codegenConfig || !pkg.codegenConfig.name || !pkg.codegenConfig.jsSrcsDir)
    fail('package.json needs codegenConfig.name and codegenConfig.jsSrcsDir (React Native codegen)');
  const t = pkg.typedNative || {};
  const cfg = {
    models: 'src/native-models',
    specs: 'typed-specs',
    wrappers: 'src/turbo',
    native: 'native/generated',
    copy: [],
    platformModules: {},
    ...t,
  };
  if (t.kotlin) cfg.kotlin = {out: 'native/generated/kotlin', ...t.kotlin};
  if (t.swift) cfg.swift = {out: 'native/generated/swift', prefix: '', ...t.swift};
  return {pkg, cfg};
}

function tsFiles(dir) {
  if (!fs.existsSync(dir)) return [];
  return fs.readdirSync(dir, {withFileTypes: true}).flatMap(e => {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) return tsFiles(p);
    return /\.tsx?$/.test(e.name) && !e.name.endsWith('.d.ts') ? [p] : [];
  });
}

function filesUnder(dir) {
  if (!fs.existsSync(dir)) return [];
  return fs.readdirSync(dir, {withFileTypes: true}).flatMap(e => {
    const p = path.join(dir, e.name);
    return e.isDirectory() ? filesUnder(p) : [p];
  });
}

const isGenerated = file => fs.readFileSync(file, 'utf8').slice(0, 300).includes(GENERATED_MARK);

// Mirrors `from` into `to`: writes new/changed files, removes files `to` has
// that `from` doesn't (only those `owned` allows), leaves the rest untouched.
function sync(from, to, owned = () => true) {
  let changed = 0;
  const produced = new Set();
  for (const src of filesUnder(from)) {
    const dst = path.join(to, path.relative(from, src));
    produced.add(dst);
    const content = fs.readFileSync(src);
    if (fs.existsSync(dst) && fs.readFileSync(dst).equals(content)) continue;
    fs.mkdirSync(path.dirname(dst), {recursive: true});
    fs.writeFileSync(dst, content);
    changed++;
  }
  for (const dst of filesUnder(to))
    if (!produced.has(dst) && owned(dst)) {
      fs.rmSync(dst);
      changed++;
    }
  return changed;
}

function copyExternalModels(root, cfg) {
  for (const c of cfg.copy) {
    const dest = path.join(root, c.to);
    fs.mkdirSync(dest, {recursive: true});
    for (const f of c.files) {
      const content = fs.readFileSync(path.resolve(root, c.from, f));
      const dst = path.join(dest, f);
      if (!fs.existsSync(dst) || !fs.readFileSync(dst).equals(content)) fs.writeFileSync(dst, content);
    }
  }
}

function buildCodegen() {
  // TYPED_NATIVE_BUILD_DIR: use an existing CMake build of this repo (ctest, CI)
  const buildDir = process.env.TYPED_NATIVE_BUILD_DIR || path.join(perfRoot, 'build');
  const run = (cmd, a) => {
    try {
      execFileSync(cmd, a, {stdio: ['ignore', 'pipe', 'inherit']});
    } catch {
      fail(`building codegen_cli failed (${cmd} ${a.join(' ')}; see errors above)`);
    }
  };
  const codegen = path.join(buildDir, 'codegen_cli');
  // Skip CMake when the binary is newer than its sources: even a no-op
  // `cmake --build` starts dozens of processes, which can take a minute on a
  // busy machine and runs on every app build.
  const sources = [path.join(perfRoot, 'CMakeLists.txt'), path.join(perfRoot, 'cpp', 'src', 'main.cpp'),
    ...filesUnder(path.join(perfRoot, 'cpp', 'src', 'generator')),
    ...filesUnder(path.join(perfRoot, 'cpp', 'include', 'generator'))];
  const mtime = f => fs.statSync(f).mtimeMs;
  if (fs.existsSync(codegen) && sources.every(f => mtime(f) <= mtime(codegen))) return {codegen, buildDir};
  if (!fs.existsSync(path.join(buildDir, 'CMakeCache.txt'))) run('cmake', ['-S', perfRoot, '-B', buildDir]);
  run('cmake', ['--build', buildDir, '--target', 'codegen_cli']);
  return {codegen, buildDir};
}

// Generates everything for the app at `root`; returns the number of files changed.
function generate(root, tools) {
  const {pkg, cfg} = readPackage(root);
  const at = p => path.join(root, p);
  const inputs = [...tsFiles(at(cfg.models)), ...tsFiles(at(cfg.specs))];
  if (inputs.length === 0) fail(`no .ts files in ${cfg.models} or ${cfg.specs}`);

  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'typed-native-'));
  let changed = 0;
  let modules = [];
  try {
    const out = {
      models: path.join(tmp, 'native', 'models'),
      modules: path.join(tmp, 'native', 'modules'),
      kotlin: path.join(tmp, 'kotlin'),
      swift: path.join(tmp, 'swift'),
    };
    // Loose specs and wrappers import each other / the typed specs by relative
    // path, so codegen_cli writes them in place (only when changed).
    const cli = [
      '--out', out.models,
      '--rn-native-out', out.modules,
      '--rn-spec-out', at(pkg.codegenConfig.jsSrcsDir),
      '--rn-wrapper-out', at(cfg.wrappers),
      '--rn-spec-header', `${pkg.codegenConfig.name}JSI.h`,
    ];
    if (cfg.kotlin) {
      if (!cfg.kotlin.package) fail('typedNative.kotlin needs a package');
      cli.push('--kotlin-out', out.kotlin, '--kotlin-package', cfg.kotlin.package);
    }
    if (cfg.swift) cli.push('--swift-out', out.swift, '--swift-prefix', cfg.swift.prefix);
    for (const m of Object.keys(cfg.platformModules)) cli.push('--rn-platform-module', m);
    let stdout;
    try {
      // cwd: stable paths in banners
      stdout = execFileSync(tools.codegen, [...cli, ...inputs].map(String), {cwd: root, stdio: ['ignore', 'pipe', 'inherit']}).toString();
    } catch {
      fail('code generation failed (see errors above)');
    }
    modules = [...stdout.matchAll(/generated (?:platform )?TurboModule (\S+)/g)].map(m => m[1]);

    // runtime headers the generated C++ includes
    const support = path.join(tmp, 'native');
    for (const [from, to] of [
      ['cpp/include/json/json_support.hpp', 'json/json_support.hpp'],
      ['cpp/include/support/value_types.hpp', 'support/value_types.hpp'],
      ['cpp/include/bridging/bridging_support.hpp', 'bridging/bridging_support.hpp'],
    ]) {
      fs.mkdirSync(path.dirname(path.join(support, to)), {recursive: true});
      fs.copyFileSync(path.join(perfRoot, from), path.join(support, to));
    }
    const nlohmann = path.join(tmp, 'third_party', 'nlohmann');
    fs.mkdirSync(nlohmann, {recursive: true});
    fs.copyFileSync(path.join(tools.buildDir, '_deps/nlohmann_json-src/single_include/nlohmann/json.hpp'),
                    path.join(nlohmann, 'json.hpp'));

    // kotlin/swift dirs may sit inside <native>: sync <native> without them
    const platformDirs = [cfg.kotlin && at(cfg.kotlin.out), cfg.swift && at(cfg.swift.out)].filter(Boolean);
    changed += sync(path.join(tmp, 'native'), at(cfg.native),
                    f => !platformDirs.some(d => f.startsWith(path.resolve(d) + path.sep)));
    changed += sync(path.join(tmp, 'third_party'), path.join(path.dirname(at(cfg.native)), 'third_party'));
    if (cfg.kotlin) changed += sync(out.kotlin, at(cfg.kotlin.out));
    if (cfg.swift) changed += sync(out.swift, at(cfg.swift.out));
  } finally {
    fs.rmSync(tmp, {recursive: true, force: true});
  }

  // stale loose specs / wrappers: generated files whose module no longer exists
  for (const [dir, nameOf] of [[at(pkg.codegenConfig.jsSrcsDir), m => m], [at(cfg.wrappers), m => m.slice(6)]])
    for (const f of filesUnder(dir))
      if (isGenerated(f) && !modules.some(m => path.basename(f, '.ts') === nameOf(m))) {
        fs.rmSync(f);
        changed++;
      }

  // iOS: every module needs its provider registered with RN's codegen
  const ios = (pkg.codegenConfig.ios = pkg.codegenConfig.ios || {});
  const providers = (ios.modulesProvider = ios.modulesProvider || {});
  let pkgChanged = false;
  for (const m of modules) {
    const provider = cfg.platformModules[m] || `${m}Provider`;
    if (providers[m] !== provider) {
      providers[m] = provider;
      pkgChanged = true;
    }
  }
  if (pkgChanged) {
    fs.writeFileSync(path.join(root, 'package.json'), JSON.stringify(pkg, null, 2) + '\n');
    changed++;
  }
  return {changed, inputs: inputs.length, modules, pkgChanged};
}

// --check: generate into a mirror of the app and compare with what's there.
function checkDrift(tools, root = appRoot) {
  const {pkg, cfg} = readPackage(root);
  const mirror = fs.mkdtempSync(path.join(os.tmpdir(), 'typed-native-check-'));
  const problems = [];
  try {
    // model copies kept outside the app must be current too
    for (const c of cfg.copy)
      for (const f of c.files) {
        const src = path.resolve(root, c.from, f);
        const dst = path.join(root, c.to, f);
        if (!fs.existsSync(dst) || !fs.readFileSync(dst).equals(fs.readFileSync(src))) problems.push(`stale copy: ${path.join(c.to, f)}`);
      }
    for (const rel of ['package.json', cfg.models, cfg.specs]) {
      const src = path.join(root, rel);
      if (fs.existsSync(src)) fs.cpSync(src, path.join(mirror, rel), {recursive: true});
    }
    generate(mirror, tools);
    const compare = (rel, onlyGenerated) => {
      const a = path.join(root, rel);
      const b = path.join(mirror, rel);
      const files = new Set([...filesUnder(a), ...filesUnder(b).map(f => path.join(a, path.relative(b, f)))]);
      for (const f of files) {
        const g = path.join(b, path.relative(a, f));
        const has = fs.existsSync(f);
        const want = fs.existsSync(g);
        if (onlyGenerated && has && !want && !isGenerated(f)) continue;
        if (!want) problems.push(`not generated (stale or hand-made): ${path.relative(root, f)}`);
        else if (!has) problems.push(`missing: ${path.relative(root, f)}`);
        else if (!fs.readFileSync(f).equals(fs.readFileSync(g))) problems.push(`differs from the generator: ${path.relative(root, f)}`);
      }
    };
    compare(cfg.native, false);
    compare(path.join(path.dirname(cfg.native), 'third_party'), false);
    if (cfg.kotlin) compare(cfg.kotlin.out, false);
    if (cfg.swift) compare(cfg.swift.out, false);
    compare(pkg.codegenConfig.jsSrcsDir, true);
    compare(cfg.wrappers, true);
    const want = JSON.parse(fs.readFileSync(path.join(mirror, 'package.json'), 'utf8')).codegenConfig.ios.modulesProvider;
    const have = (pkg.codegenConfig.ios || {}).modulesProvider || {};
    if (JSON.stringify(want) !== JSON.stringify(have)) problems.push('package.json codegenConfig.ios.modulesProvider is out of date');
  } finally {
    fs.rmSync(mirror, {recursive: true, force: true});
  }
  return problems;
}

// ---------------------------------------------------------------------------
// Source checksums (Phase 6). codegen_cli stamps every file it generates from
// TypeScript with
//   // typed-native-sources: fnv1a64=<hash> <source>|<import>|...
// (see cpp/include/generator/source_stamp.hpp). Re-hashing the listed sources
// tells whether the file is out of date without building or running the
// generator, so this is fast enough for a pre-commit hook or a watcher start.
// ---------------------------------------------------------------------------
const STAMP = /typed-native-sources: fnv1a64=([0-9a-f]{16}) (.+)$/m;

// FNV-1a 64 over each source's bytes, each followed by a 0 byte (as in C++).
function sourcesHash(buffers) {
  const prime = 0x100000001b3n;
  const mask = 0xffffffffffffffffn;
  let hash = 0xcbf29ce484222325n;
  for (const buffer of buffers) {
    for (const byte of [...buffer, 0]) hash = ((hash ^ BigInt(byte)) * prime) & mask;
  }
  return hash.toString(16).padStart(16, '0');
}

// Directories holding files generated from the app's TypeScript.
function generatedDirs(root, pkg, cfg) {
  const dirs = [cfg.native, pkg.codegenConfig.jsSrcsDir, cfg.wrappers];
  if (cfg.kotlin) dirs.push(cfg.kotlin.out);
  if (cfg.swift) dirs.push(cfg.swift.out);
  return [...new Set(dirs.map(d => path.join(root, d)))];
}

// Returns [{file, reason}] for every generated file whose TS sources changed,
// disappeared, or that carries no stamp. Only reads files; never generates.
function verifySources(root) {
  const {pkg, cfg} = readPackage(root);
  const stale = [];
  let checked = 0;
  const resolveSource = p => [path.resolve(root, p), path.resolve(perfRoot, p)].find(f => fs.existsSync(f));
  const seen = new Set(); // kotlin/swift dirs may sit inside <native>
  for (const dir of generatedDirs(root, pkg, cfg))
    for (const file of filesUnder(dir)) {
      if (seen.has(file)) continue;
      seen.add(file);
      const head = fs.readFileSync(file, 'utf8').slice(0, 1000);
      // only files generated from a TS file carry a stamp; the runtime and
      // registry files ("from the codegen_cli runtime", ...) have no single source
      if (!/AUTO-GENERATED from \S+\.tsx?\b/.test(head)) continue;
      checked++;
      const rel = path.relative(root, file);
      const m = STAMP.exec(head);
      if (!m) {
        stale.push({file: rel, reason: 'no source checksum (generated by an older codegen_cli)'});
        continue;
      }
      const sources = m[2].trim().split('|');
      const missing = sources.filter(s => !resolveSource(s));
      if (missing.length) {
        stale.push({file: rel, reason: `source no longer exists: ${missing.join(', ')}`});
        continue;
      }
      if (sourcesHash(sources.map(s => fs.readFileSync(resolveSource(s)))) !== m[1])
        stale.push({file: rel, reason: `${sources[0]}${sources.length > 1 ? ` (or an import of it)` : ''} changed since it was generated`});
    }
  return {stale, checked};
}

function regenerate(root) {
  const tools = buildCodegen();
  const {cfg} = readPackage(root);
  copyExternalModels(root, cfg);
  return generate(root, tools);
}

module.exports = {TypedNativeError, perfRoot, readPackage, tsFiles, buildCodegen, copyExternalModels,
                  generate, regenerate, checkDrift, verifySources, sourcesHash};

function main() {
  const shown = path.relative(process.cwd(), appRoot) || '.';
  if (args.includes('--watch')) {
    require('./watch').watch(appRoot);
    return;
  }
  if (args.includes('--verify')) {
    const {stale, checked} = verifySources(appRoot);
    if (stale.length) {
      console.error(`typed-native --verify: ${stale.length} of ${checked} generated file(s) are out of sync with their TypeScript (run: npx typed-native ${shown})`);
      for (const s of stale) console.error(`  ${s.file}: ${s.reason}`);
      process.exitCode = 1;
    } else console.log(`typed-native --verify: ${checked} generated file(s) match their TypeScript sources`);
    return;
  }
  if (check) {
    const problems = checkDrift(buildCodegen());
    if (problems.length) {
      console.error(`typed-native --check: generated files are out of date (run: npx typed-native ${shown})`);
      for (const p of problems) console.error(`  ${p}`);
      process.exitCode = 1;
    } else console.log('typed-native --check: generated files are up to date');
    return;
  }
  const r = regenerate(appRoot);
  console.log(`typed-native: ${r.inputs} inputs, ${r.changed} file(s) updated`);
  if (r.pkgChanged) console.log('typed-native: registered module providers in package.json codegenConfig.ios.modulesProvider');
}

if (require.main === module) {
  try {
    main();
  } catch (e) {
    if (!(e instanceof TypedNativeError)) throw e;
    console.error(`typed-native: ${e.message}`);
    process.exit(1);
  }
}
