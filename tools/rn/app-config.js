// ===========================================================================
// Reads and checks an app's ts-codegen setup. Every misstep is reported as a
// TsCodegenError whose message says what is wrong and how to fix it; the CLI,
// the watcher and the Gradle / Xcode hooks all go through here.
// ===========================================================================
'use strict';
const fs = require('fs');
const path = require('path');

// Thrown for expected failures; the CLI prints the message and exits 1, the
// watcher keeps going.
class TsCodegenError extends Error {}
function fail(message) {
  throw new TsCodegenError(message);
}

const MIN_REACT_NATIVE = [0, 80];

const DEFAULTS = {
  models: 'src/native-models',
  specs: 'typed-specs',
  wrappers: 'src/turbo',
  native: 'native/generated',
};


function readJson(file, what) {
  try {
    return JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch (e) {
    fail(`${what} isn't valid JSON (${path.relative(process.cwd(), file)}): ${e.message}`);
  }
}

// The app's package.json, unchecked (init and the doctor read it before it's complete).
function readPackageJson(root) {
  const file = path.join(root, 'package.json');
  if (!fs.existsSync(file))
    fail(`no package.json in ${path.resolve(root)}: run ts-codegen from your React Native app's folder ` +
         `(the one with package.json), or pass it: npx ts-codegen <app folder>`);
  return readJson(file, 'package.json');
}

// The installed React Native version as [major, minor], or null.
function reactNativeVersion(root) {
  try {
    const file = require.resolve('react-native/package.json', {paths: [root]});
    const [major, minor] = readJson(file, 'react-native/package.json').version.split('.').map(Number);
    return [major, minor];
  } catch (e) {
    if (e instanceof TsCodegenError) throw e;
    return null;
  }
}

// The app's configuration: package.json's codegenConfig and tsCodegen, checked.
function readPackage(root) {
  const pkg = readPackageJson(root);
  const cg = pkg.codegenConfig;
  if (!cg)
    fail('package.json has no "codegenConfig", which React Native\'s codegen needs to find your specs. ' +
         'Run `npx ts-codegen init` to add one, or add {"name": "AppSpecs", "type": "modules", "jsSrcsDir": "specs"}.');
  if (!cg.name) fail('package.json codegenConfig has no "name" (e.g. "AppSpecs"): React Native names the generated spec library after it.');
  if (!cg.jsSrcsDir)
    fail('package.json codegenConfig has no "jsSrcsDir": the folder ts-codegen writes React Native\'s loose specs to (e.g. "specs").');
  if (cg.type && cg.type !== 'modules' && cg.type !== 'all')
    fail(`package.json codegenConfig.type is "${cg.type}"; TurboModules need "modules" or "all".`);

  const t = pkg.tsCodegen || {};
  for (const key of Object.keys(t))
    if (!['models', 'specs', 'wrappers', 'native', 'copy', 'kotlin', 'swift', 'platformModules'].includes(key))
      fail(`package.json tsCodegen has an unknown key "${key}" (known: models, specs, wrappers, native, copy, kotlin, swift, platformModules).`);
  const cfg = {...DEFAULTS, copy: [], platformModules: {}, ...t};
  if (t.kotlin) cfg.kotlin = {out: 'native/generated/kotlin', ...t.kotlin};
  if (t.swift) cfg.swift = {out: 'native/generated/swift', prefix: '', ...t.swift};
  if (cfg.kotlin && !cfg.kotlin.package)
    fail('package.json tsCodegen.kotlin needs a "package" for the generated Kotlin, e.g. {"package": "com.example.app.models"}.');

  const same = (a, b) => path.resolve(root, a) === path.resolve(root, b);
  if (same(cg.jsSrcsDir, cfg.specs))
    fail(`codegenConfig.jsSrcsDir and tsCodegen.specs are both "${cfg.specs}": ts-codegen writes React Native's loose specs ` +
         `to jsSrcsDir and would overwrite your typed specs. Point jsSrcsDir to its own folder, e.g. "specs".`);
  if (same(cg.jsSrcsDir, cfg.models))
    fail(`codegenConfig.jsSrcsDir and tsCodegen.models are both "${cfg.models}"; give the loose specs their own folder, e.g. "specs".`);
  // models are required; specs (TurboModules) are optional
  if (!fs.existsSync(path.join(root, cfg.models)))
    fail(`the models folder "${cfg.models}" (tsCodegen.models) doesn't exist in ${path.resolve(root)}. ` +
         'Create it, point tsCodegen.models to your folder, or run `npx ts-codegen init`.');
  for (const c of cfg.copy)
    if (!c.from || !c.to || !Array.isArray(c.files))
      fail('each tsCodegen.copy entry needs "from", "files" (an array) and "to".');
  const version = reactNativeVersion(root);
  if (version && (version[0] < MIN_REACT_NATIVE[0] || (version[0] === MIN_REACT_NATIVE[0] && version[1] < MIN_REACT_NATIVE[1])))
    fail(`React Native ${version.join('.')} is installed; ts-codegen needs ${MIN_REACT_NATIVE.join('.')} or newer.`);
  return {pkg, cfg};
}

// Checks that need the generator's output: every C++ module has its class,
// every platformModules entry names a spec.
function checkModules(root, cfg, cxxModules, platformModules) {
  const modulesDir = path.join(root, path.dirname(cfg.native), 'modules');
  for (const m of cxxModules) {
    const base = m.replace(/^Native/, '');
    const header = path.join(modulesDir, `${base}Module.h`);
    if (!fs.existsSync(header))
      fail(`${m} is a C++ TurboModule, but ${path.relative(root, header)} doesn't exist. Create it with\n` +
           `    class ${base}Module : public facebook::react::${m}Typed { ... };\n` +
           `  or, if the module is written in Kotlin/Swift, list it in package.json tsCodegen.platformModules.`);
  }
  for (const m of Object.keys(cfg.platformModules))
    if (!platformModules.includes(m))
      fail(`package.json tsCodegen.platformModules lists "${m}", but no typed spec in ${cfg.specs} declares it ` +
           `(a spec's name is its file name, e.g. ${cfg.specs}/${m}.ts).`);
  if (platformModules.length && !cfg.kotlin && !cfg.swift)
    fail(`${platformModules.join(', ')} ${platformModules.length > 1 ? 'are' : 'is'} implemented in Kotlin/Swift (tsCodegen.platformModules), ` +
         'but neither tsCodegen.kotlin nor tsCodegen.swift is set, so nothing would be generated for it.');
}

// Leftovers of the manual setup (before autolinking) that now do the work
// twice or no longer compile: [{file, line, text, fix}].
function findLeftovers(root) {
  const found = [];
  const scan = (relPath, checks) => {
    const file = path.join(root, relPath);
    if (!fs.existsSync(file)) return;
    fs.readFileSync(file, 'utf8').split('\n').forEach((text, i) => {
      for (const [re, fix] of checks)
        if (re.test(text)) found.push({file: relPath, line: i + 1, text: text.trim(), fix});
    });
  };
  scan('ios/Podfile', [
    [/(ts_codegen|typed_native)(\.rb)?['"]/, 'remove it: autolinking loads ts-codegen'],
    [/(ts_codegen|typed_native)_(generate|configure)!/, 'remove it: autolinking runs this at pod install'],
  ]);
  scan('android/app/build.gradle', [[/(ts-codegen|typed-native)\.gradle/, 'remove it: autolinking adds the generate step']]);
  // the manual setup's own jni/CMakeLists.txt, deleted but still referenced
  if (!fs.existsSync(path.join(root, 'android/app/src/main/jni/CMakeLists.txt')))
    scan('android/app/build.gradle', [[/path\s*=?\s*["']src\/main\/jni\/CMakeLists\.txt["']/,
      "src/main/jni/CMakeLists.txt doesn't exist: remove the externalNativeBuild { cmake { path ... } } block, " +
      'and React Native uses its default CMakeLists.txt']]);
  scan('android/app/src/main/jni/CMakeLists.txt', [
    [/(TsCodegen|TypedNative)\.cmake|(ts_codegen|typed_native)_setup/, 'remove it: autolinking compiles native/modules'],
  ]);
  scan('android/app/src/main/jni/OnLoad.cpp', [
    [/ts_codegen_modules\.h|typed_modules\.h/, 'remove it: C++ modules now register themselves (the header is no longer generated)'],
    [/tsCodegenModuleProvider|typedNativeModuleProvider/, 'remove it: C++ modules now register themselves'],
  ]);
  return found;
}

module.exports = {TsCodegenError, fail, DEFAULTS, readPackageJson, readPackage, reactNativeVersion, checkModules,
                  findLeftovers, MIN_REACT_NATIVE};
