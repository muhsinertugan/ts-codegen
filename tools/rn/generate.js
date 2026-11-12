#!/usr/bin/env node
// ===========================================================================
// ts-codegen generator for a React Native app or library.
//
//   ts-codegen init [app root]         set an app up: package.json, folders, an example
//   ts-codegen <app root>            regenerate (only changed files are written)
//   ts-codegen <app root> --watch    regenerate whenever a model, spec or the
//                                      generator changes (watch.js, chokidar)
//   ts-codegen <app root> --verify   fast sync check: exit 1 if a generated file's
//                                      TS sources changed since it was generated
//                                      (source checksums; builds and generates nothing)
//   ts-codegen <app root> --check    full CI drift check: regenerate into a copy and
//                                      exit 1 if anything is missing, stale or edited
//   (ts-codegen is this file: the package's bin, or `node tools/rn/generate.js`)
//   Internal: --pod-install-stamp (at pod install), --check-pod-install (Xcode phase).
//
// Reads `tsCodegen` from the app's package.json (all keys optional):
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
// and runs ts-codegen on every .ts file in `models` and `specs`, producing:
//   <native>/models/      <model>.hpp + <model>.bridging.hpp
//   <native>/modules/     <Native...>.typed.h, ts_codegen_register.cpp (C++ modules)
//   <native>/{json,support,bridging}/ + <native>/../third_party/nlohmann  runtime headers
//   <kotlin.out>/, <swift.out>/   Kotlin / Swift models, runtime, platform module adapters
//   codegenConfig.jsSrcsDir/<Native...>.ts   the loose specs RN's codegen reads
//   <wrappers>/<Name>.ts                     the typed modules for app code
// and makes sure codegenConfig.ios.modulesProvider lists every Kotlin/Swift module.
//
// React Native autolinking runs this: Gradle (android/build.gradle) and
// CocoaPods (ts-codegen.podspec, tools/rn/ts_codegen.rb) call it
// automatically before React Native's own codegen.
// ===========================================================================
'use strict';
const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');
const {execFileSync} = require('child_process');
const {TsCodegenError, fail, readPackage, checkModules, findLeftovers} = require('./app-config');

const GENERATED_MARK = 'by ts-codegen';
const perfRoot = path.resolve(__dirname, '..', '..');
const args = process.argv.slice(2);
const check = args.includes('--check');
const appRoot = path.resolve(args.find(a => !a.startsWith('--')) || process.cwd());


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
      if (!fs.existsSync(path.resolve(root, c.from, f)))
        fail(`tsCodegen.copy: ${path.join(c.from, f)} doesn't exist (relative to the app's folder, ${root}).`);
      const content = fs.readFileSync(path.resolve(root, c.from, f));
      const dst = path.join(dest, f);
      if (!fs.existsSync(dst) || !fs.readFileSync(dst).equals(content)) fs.writeFileSync(dst, content);
    }
  }
}

function buildCodegen() {
  // TS_CODEGEN_BUILD_DIR: use an existing CMake build of this repo (ctest, CI)
  const buildDir = process.env.TS_CODEGEN_BUILD_DIR || path.join(perfRoot, 'build');
  const run = (cmd, a) => {
    try {
      execFileSync(cmd, a, {stdio: ['ignore', 'pipe', 'inherit']});
    } catch {
      fail(`building ts-codegen failed (${cmd} ${a.join(' ')}; see errors above)`);
    }
  };
  const codegen = path.join(buildDir, 'ts-codegen');
  // Skip CMake when the binary is newer than its sources: even a no-op
  // `cmake --build` starts dozens of processes, which can take a minute on a
  // busy machine and runs on every app build.
  const sources = [path.join(perfRoot, 'CMakeLists.txt'), path.join(perfRoot, 'cpp', 'src', 'main.cpp'),
    ...filesUnder(path.join(perfRoot, 'cpp', 'src', 'generator')),
    ...filesUnder(path.join(perfRoot, 'cpp', 'include', 'generator'))];
  const mtime = f => fs.statSync(f).mtimeMs;
  if (fs.existsSync(codegen) && sources.every(f => mtime(f) <= mtime(codegen))) return {codegen, buildDir};
  try {
    execFileSync('cmake', ['--version'], {stdio: 'ignore'});
  } catch {
    fail('building the ts-codegen generator needs CMake 3.20+ and a C++17 compiler, and `cmake` isn\'t on the PATH ' +
         '(macOS: `brew install cmake`; Android Studio\'s SDK Manager also installs one, add its bin folder to PATH).');
  }
  if (!fs.existsSync(path.join(buildDir, 'CMakeCache.txt'))) {
    process.stderr.write('ts-codegen: building the generator once (CMake), this takes a minute...\n');
    run('cmake', ['-S', perfRoot, '-B', buildDir, '-DRN_BRIDGING_CHECK_VERSIONS=', '-DCMAKE_BUILD_TYPE=Release']);
  }
  run('cmake', ['--build', buildDir, '--target', 'ts_codegen']);
  return {codegen, buildDir};
}

// Generates everything for the app at `root`; returns the number of files changed.
function generate(root, tools) {
  const {pkg, cfg} = readPackage(root);
  const at = p => path.join(root, p);
  const inputs = [...tsFiles(at(cfg.models)), ...tsFiles(at(cfg.specs))];
  if (inputs.length === 0)
    fail(`no .ts files in ${cfg.models} or ${cfg.specs}: add a model (an interface) or a typed spec, or run \`npx ts-codegen init\` for an example.`);

  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'ts-codegen-'));
  let changed = 0;
  let modules = [];
  let platformModules = [];
  try {
    const out = {
      models: path.join(tmp, 'native', 'models'),
      modules: path.join(tmp, 'native', 'modules'),
      kotlin: path.join(tmp, 'kotlin'),
      swift: path.join(tmp, 'swift'),
    };
    // Loose specs and wrappers import each other / the typed specs by relative
    // path, so ts-codegen writes them in place (only when changed).
    const cli = [
      '--out', out.models,
      '--rn-native-out', out.modules,
      '--rn-spec-out', at(pkg.codegenConfig.jsSrcsDir),
      '--rn-wrapper-out', at(cfg.wrappers),
      '--rn-spec-header', `${pkg.codegenConfig.name}JSI.h`,
    ];
    if (cfg.kotlin) {
      if (!cfg.kotlin.package) fail('tsCodegen.kotlin needs a package');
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
    platformModules = [...stdout.matchAll(/generated platform TurboModule (\S+)/g)].map(m => m[1]);
    // a C++ module without its class, a platformModules entry without a spec: say so before
    // anything is written, instead of a compile error later
    checkModules(root, cfg, modules.filter(m => !platformModules.includes(m)), platformModules);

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

  // iOS: a Kotlin/Swift module's Objective-C class is registered with React
  // Native's codegen. C++ modules register themselves (ts_codegen_register.cpp),
  // so the "<Module>Provider" entries earlier versions added are removed.
  const ios = (pkg.codegenConfig.ios = pkg.codegenConfig.ios || {});
  const providers = (ios.modulesProvider = ios.modulesProvider || {});
  let pkgChanged = false;
  for (const m of platformModules) {
    if (providers[m] !== cfg.platformModules[m]) {
      providers[m] = cfg.platformModules[m];
      pkgChanged = true;
    }
  }
  for (const m of modules.filter(m => !platformModules.includes(m)))
    if (providers[m] === `${m}Provider`) {
      delete providers[m];
      pkgChanged = true;
    }
  if (Object.keys(providers).length === 0) delete ios.modulesProvider;
  if (Object.keys(ios).length === 0) delete pkg.codegenConfig.ios;
  writeAndroidSettings(root, pkg, cfg);
  if (pkgChanged) {
    fs.writeFileSync(path.join(root, 'package.json'), JSON.stringify(pkg, null, 2) + '\n');
    changed++;
  }
  return {changed, inputs: inputs.length, modules, pkgChanged};
}

// --check: generate into a mirror of the app and compare with what's there.
function checkDrift(tools, root = appRoot) {
  const {pkg, cfg} = readPackage(root);
  const mirror = fs.mkdtempSync(path.join(os.tmpdir(), 'ts-codegen-check-'));
  const problems = [];
  try {
    // model copies kept outside the app must be current too
    for (const c of cfg.copy)
      for (const f of c.files) {
        const src = path.resolve(root, c.from, f);
        const dst = path.join(root, c.to, f);
        if (!fs.existsSync(dst) || !fs.readFileSync(dst).equals(fs.readFileSync(src))) problems.push(`stale copy: ${path.join(c.to, f)}`);
      }
    // the app's module classes too: generating checks every C++ module has one
    for (const rel of ['package.json', cfg.models, cfg.specs, path.join(path.dirname(cfg.native), 'modules')]) {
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
    const want = (JSON.parse(fs.readFileSync(path.join(mirror, 'package.json'), 'utf8')).codegenConfig.ios || {}).modulesProvider || {};
    const have = (pkg.codegenConfig.ios || {}).modulesProvider || {};
    if (JSON.stringify(want) !== JSON.stringify(have)) problems.push('package.json codegenConfig.ios.modulesProvider is out of date');
  } finally {
    fs.rmSync(mirror, {recursive: true, force: true});
  }
  return problems;
}

// ---------------------------------------------------------------------------
// Source checksums. ts-codegen stamps every file it generates from
// TypeScript with
//   // ts-codegen-sources: fnv1a64=<hash> <source>|<import>|...
// (see cpp/include/generator/source_stamp.hpp). Re-hashing the listed sources
// tells whether the file is out of date without building or running the
// generator, so this is fast enough for a pre-commit hook or a watcher start.
// ---------------------------------------------------------------------------
const STAMP = /ts-codegen-sources: fnv1a64=([0-9a-f]{16}) (.+)$/m;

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
      // registry files ("from the ts-codegen runtime", ...) have no single source
      if (!/AUTO-GENERATED from \S+\.tsx?\b/.test(head)) continue;
      checked++;
      const rel = path.relative(root, file);
      const m = STAMP.exec(head);
      if (!m) {
        stale.push({file: rel, reason: 'no source checksum (generated by an older ts-codegen)'});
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

// What ts-codegen's autolinked Android C++ build (android/cpp/CMakeLists.txt)
// needs to know about this app, next to the app's other Gradle build output.
function writeAndroidSettings(root, pkg, cfg) {
  const android = path.join(root, 'android');
  if (!fs.existsSync(android)) return;
  const native = path.join(root, cfg.native);
  const text = '# Written by ts-codegen for the autolinked C++ TurboModules; read by\n' +
    '# node_modules/ts-codegen/android/cpp/CMakeLists.txt. Rewritten on every generate.\n' +
    `set(TS_CODEGEN_MODULES_DIR "${path.join(path.dirname(native), 'modules')}")\n` +
    `set(TS_CODEGEN_NATIVE_DIR "${native}")\n` +
    `set(TS_CODEGEN_THIRD_PARTY_DIR "${path.join(path.dirname(native), 'third_party')}")\n` +
    `set(TS_CODEGEN_SPECS_TARGET react_codegen_${pkg.codegenConfig.name})\n`;
  const file = path.join(android, 'build', 'generated', 'ts-codegen', 'settings.cmake');
  if (fs.existsSync(file) && fs.readFileSync(file, 'utf8') === text) return;
  fs.mkdirSync(path.dirname(file), {recursive: true});
  fs.writeFileSync(file, text);
}

// --- "forgot pod install": React Native's iOS codegen runs at pod install, so
// a spec changed since then isn't in the native build. pod install records a
// digest of the loose specs; the Xcode build phase compares.
function specsDigest(root) {
  const {pkg} = readPackage(root);
  const hash = crypto.createHash('sha256').update(JSON.stringify(pkg.codegenConfig));
  for (const f of filesUnder(path.join(root, pkg.codegenConfig.jsSrcsDir)).sort())
    hash.update(path.relative(root, f)).update(fs.readFileSync(f));
  return hash.digest('hex');
}

const podStampFile = root => path.join(root, 'ios', 'build', 'generated', 'ts-codegen', 'pod-install.stamp');

function writePodInstallStamp(root) {
  fs.mkdirSync(path.dirname(podStampFile(root)), {recursive: true});
  fs.writeFileSync(podStampFile(root), specsDigest(root) + '\n');
}

// null when pod install is current, else why not.
function podInstallProblem(root) {
  if (!fs.existsSync(podStampFile(root)))
    return 'pod install hasn\'t run with ts-codegen yet';
  if (fs.readFileSync(podStampFile(root), 'utf8').trim() !== specsDigest(root))
    return 'a TurboModule spec changed since the last pod install (React Native\'s iOS codegen only reads specs at pod install)';
  return null;
}

function regenerate(root) {
  const tools = buildCodegen();
  const {cfg} = readPackage(root);
  copyExternalModels(root, cfg);
  return generate(root, tools);
}

module.exports = {TsCodegenError, perfRoot, readPackage, tsFiles, buildCodegen, copyExternalModels,
                  generate, regenerate, checkDrift, verifySources, sourcesHash, writePodInstallStamp, podInstallProblem};

function main() {
  const shown = path.relative(process.cwd(), appRoot) || '.';
  if (args[0] === 'init') {
    require('./init').init(path.resolve(args[1] && !args[1].startsWith('--') ? args[1] : process.cwd()), args);
    return;
  }
  if (args.includes('--pod-install-stamp')) { // ts_codegen.rb, at pod install
    writePodInstallStamp(appRoot);
    return;
  }
  if (args.includes('--check-pod-install')) { // the Xcode build phase
    const problem = podInstallProblem(appRoot);
    if (problem) {
      // Xcode shows "error: ..." lines from a build phase as build errors
      console.error(`error: ${problem}. Run: cd ios && pod install`);
      process.exitCode = 1;
    }
    return;
  }
  if (args.includes('--watch')) {
    require('./watch').watch(appRoot);
    return;
  }
  if (args.includes('--verify')) {
    const {stale, checked} = verifySources(appRoot);
    if (stale.length) {
      console.error(`ts-codegen --verify: ${stale.length} of ${checked} generated file(s) are out of sync with their TypeScript (run: npx ts-codegen ${shown})`);
      for (const s of stale) console.error(`  ${s.file}: ${s.reason}`);
      process.exitCode = 1;
    } else console.log(`ts-codegen --verify: ${checked} generated file(s) match their TypeScript sources`);
    return;
  }
  if (check) {
    const problems = checkDrift(buildCodegen());
    if (problems.length) {
      console.error(`ts-codegen --check: generated files are out of date (run: npx ts-codegen ${shown})`);
      for (const p of problems) console.error(`  ${p}`);
      process.exitCode = 1;
    } else console.log('ts-codegen --check: generated files are up to date');
    return;
  }
  for (const l of findLeftovers(appRoot))
    console.error(`ts-codegen: warning: ${l.file}:${l.line}: \`${l.text}\` is from the manual setup; ${l.fix}`);
  const r = regenerate(appRoot);
  console.log(`ts-codegen: ${r.inputs} inputs, ${r.changed} file(s) updated`);
  if (r.pkgChanged) console.log('ts-codegen: updated package.json codegenConfig.ios.modulesProvider (Kotlin/Swift modules)');
}

if (require.main === module) {
  try {
    main();
  } catch (e) {
    if (!(e instanceof TsCodegenError)) throw e;
    console.error(`ts-codegen: ${e.message}`);
    process.exit(1);
  }
}
