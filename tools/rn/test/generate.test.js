// ===========================================================================
// Tests for tools/rn (generate.js, watch.js) against a throwaway app:
//   node --test tools/rn/test          (also registered with ctest as ToolsRn)
// They need a CMake build of this repo (ts-codegen + the fetched nlohmann
// headers): ./build by default, or TS_CODEGEN_BUILD_DIR.
// ===========================================================================
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {test, beforeEach, afterEach} = require('node:test');
const gen = require('../generate');
const {watch} = require('../watch');

const MONEY = `export enum Currency { USD = "usd", EUR = "eur" }
export interface Money { amount: number; currency: Currency; }
`;
const ORDER = `import type { Money } from "./money";
export type OrderStatus = "open" | "paid";
export interface Order { id: string; total: Money; status: OrderStatus; note?: string; }
`;
const SPEC = `import type {TurboModule} from 'react-native';
import type {Order} from '../src/native-models/order';

export interface Spec extends TurboModule {
  echoOrder(order: Order): Order;
  fetchOrder(id: string): Promise<Order>;
}
`;

let app;
const at = (...p) => path.join(app, ...p);
const write = (rel, text) => {
  fs.mkdirSync(path.dirname(at(rel)), {recursive: true});
  fs.writeFileSync(at(rel), text);
};
const read = rel => fs.readFileSync(at(rel), 'utf8');

beforeEach(() => {
  app = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'ts-codegen-test-')));
  write('package.json', JSON.stringify({
    name: 'TestApp',
    codegenConfig: {name: 'AppSpecs', type: 'modules', jsSrcsDir: 'specs'},
    tsCodegen: {kotlin: {package: 'com.example.typed'}, swift: {}},
  }, null, 2) + '\n');
  write('src/native-models/money.ts', MONEY);
  write('src/native-models/order.ts', ORDER);
  write('typed-specs/NativeShop.ts', SPEC);
  write('native/modules/ShopModule.h', '// the app\'s C++ module (not compiled by these tests)\n');
});
afterEach(() => fs.rmSync(app, {recursive: true, force: true}));

test('generates models, the module and its registration; a second run changes nothing', () => {
  const first = gen.regenerate(app);
  assert.deepEqual(first.modules, ['NativeShop']);
  for (const f of [
    'native/generated/models/order.hpp', 'native/generated/models/order.bridging.hpp',
    'native/generated/models/money.hpp', 'native/generated/modules/NativeShop.typed.h',
    'native/generated/modules/ts_codegen_register.cpp', 'native/generated/json/json_support.hpp',
    'native/third_party/nlohmann/json.hpp', 'native/generated/kotlin/Order.kt',
    'native/generated/swift/Order.swift', 'specs/NativeShop.ts', 'src/turbo/Shop.ts',
  ]) assert.ok(fs.existsSync(at(f)), `missing ${f}`);
  assert.match(read('native/generated/models/order.hpp'), /struct Order/);
  assert.match(read('native/generated/modules/ts_codegen_register.cpp'), /registerCxxModuleToGlobalModuleMap\(std::string\(NativeShopTyped::kModuleName\)/);
  // C++ modules register themselves: no iOS module provider entry
  assert.equal(JSON.parse(read('package.json')).codegenConfig.ios, undefined);

  const second = gen.regenerate(app);
  assert.equal(second.changed, 0);
});

test('a model the generator refuses throws a TsCodegenError (no process exit)', () => {
  write('src/native-models/order.ts', ORDER.replace('note?: string', 'note?: Date'));
  assert.throws(() => gen.regenerate(app), gen.TsCodegenError);
});

test('sourcesHash is FNV-1a 64 over each source plus a 0 byte, like the C++ side', () => {
  // the same reference values are asserted in cpp/tests/test_generator.cpp
  assert.equal(gen.sourcesHash([Buffer.from('a')]), '089be207b544f1e4');
  assert.equal(gen.sourcesHash([Buffer.from('export type A = string;\n'), Buffer.from('export type B = number;\n')]),
               '08b3ef8e8214054c');
});

test('--verify: clean after generating; flags a changed source, a changed import and a deleted source', () => {
  gen.regenerate(app);
  let r = gen.verifySources(app);
  assert.deepEqual(r.stale, []);
  assert.ok(r.checked >= 8, `only ${r.checked} files carry a checksum`);
  assert.match(read('native/generated/models/order.hpp'),
               /ts-codegen-sources: fnv1a64=[0-9a-f]{16} src\/native-models\/order\.ts\|src\/native-models\/money\.ts/);

  // money.ts is imported by order.ts, which the spec imports: all of them are stale
  write('src/native-models/money.ts', MONEY + '// changed\n');
  const stale = gen.verifySources(app).stale.map(s => s.file);
  for (const f of ['native/generated/models/money.hpp', 'native/generated/models/order.hpp',
                   'native/generated/modules/NativeShop.typed.h', 'specs/NativeShop.ts', 'src/turbo/Shop.ts'])
    assert.ok(stale.includes(f), `${f} should be stale, got ${stale.join(', ')}`);
  assert.equal(new Set(stale).size, stale.length, 'a file is listed twice');

  gen.regenerate(app);
  assert.deepEqual(gen.verifySources(app).stale, []);

  fs.rmSync(at('typed-specs/NativeShop.ts'));
  r = gen.verifySources(app);
  assert.ok(r.stale.some(s => s.file === 'specs/NativeShop.ts' && /no longer exists/.test(s.reason)));
});

test('--check: clean after generating; reports a hand-edited and a missing file', () => {
  gen.regenerate(app);
  const tools = gen.buildCodegen();
  assert.deepEqual(gen.checkDrift(tools, app), []);

  fs.appendFileSync(at('native/generated/models/order.hpp'), '// edited by hand\n');
  fs.rmSync(at('native/generated/kotlin/Order.kt'));
  const problems = gen.checkDrift(tools, app).join('\n');
  assert.match(problems, /differs from the generator: native\/generated\/models\/order\.hpp/);
  assert.match(problems, /missing: native\/generated\/kotlin\/Order\.kt/);
});

test('--watch: regenerates on a change, survives an error, and picks up the fix', async () => {
  const log = console.log, error = console.error;
  const lines = [];
  console.log = console.error = (...a) => lines.push(a.join(' '));
  const until = async (what, done) => {
    for (let i = 0; i < 200; i++) {
      if (done()) return;
      await new Promise(r => setTimeout(r, 50));
    }
    assert.fail(`timed out waiting for ${what}; log:\n${lines.join('\n')}`);
  };
  const watcher = watch(app); // nothing generated yet: generates on start
  try {
    await until('the watcher to be ready', () => lines.some(l => /watching/.test(l)));
    assert.ok(fs.existsSync(at('native/generated/models/order.hpp')));

    write('src/native-models/order.ts', ORDER.replace('note?: string', 'note?: string; priority?: number'));
    await until('priority in order.hpp', () => /priority/.test(read('native/generated/models/order.hpp')));

    write('src/native-models/order.ts', ORDER.replace('note?: string', 'note?: Date'));
    await until('the error to be reported', () => lines.some(l => /still watching/.test(l)));
    assert.match(read('native/generated/models/order.hpp'), /priority/); // the last good output stays

    write('src/native-models/order.ts', ORDER);
    await until('priority gone from order.hpp', () => !/priority/.test(read('native/generated/models/order.hpp')));
    assert.deepEqual(gen.verifySources(app).stale, []);
  } finally {
    await watcher.close();
    console.log = log;
    console.error = error;
  }
});


// --- setup and missteps ---------------------------------------------------------

const setPackage = change => {
  const pkg = JSON.parse(read('package.json'));
  change(pkg);
  write('package.json', JSON.stringify(pkg, null, 2) + '\n');
};
const errorOf = fn => {
  try {
    fn();
  } catch (e) {
    assert.ok(e instanceof gen.TsCodegenError, `not a TsCodegenError: ${e}`);
    return e.message;
  }
  assert.fail('no error');
};

test('every misstep is a clear error that says how to fix it', () => {
  setPackage(p => delete p.codegenConfig);
  assert.match(errorOf(() => gen.regenerate(app)), /no "codegenConfig".*npx ts-codegen init/s);

  setPackage(p => (p.codegenConfig = {name: 'AppSpecs', jsSrcsDir: 'typed-specs'}));
  assert.match(errorOf(() => gen.regenerate(app)), /jsSrcsDir and tsCodegen.specs are both "typed-specs".*overwrite your typed specs/);

  setPackage(p => {
    p.codegenConfig.jsSrcsDir = 'specs';
    p.tsCodegen.models = 'src/models-typo';
  });
  assert.match(errorOf(() => gen.regenerate(app)), /models folder "src\/models-typo" \(tsCodegen.models\) doesn't exist/);

  setPackage(p => {
    p.tsCodegen.models = 'src/native-models';
    p.tsCodegen.platformModules = {NativeShopx: 'ShopModule'};
  });
  assert.match(errorOf(() => gen.regenerate(app)), /platformModules lists "NativeShopx", but no typed spec/);

  setPackage(p => delete p.tsCodegen.platformModules);
  fs.rmSync(at('native/modules/ShopModule.h'));
  assert.match(errorOf(() => gen.regenerate(app)), /NativeShop is a C\+\+ TurboModule, but native\/modules\/ShopModule.h doesn't exist.*class ShopModule : public facebook::react::NativeShopTyped/s);
  // nothing was written: the error came before
  assert.ok(!fs.existsSync(at('native/generated/modules/NativeShop.typed.h')));
});

test('provider entries of earlier versions are removed; platform modules keep theirs', () => {
  setPackage(p => (p.codegenConfig.ios = {modulesProvider: {NativeShop: 'NativeShopProvider', NativeOther: 'Kept'}}));
  gen.regenerate(app);
  assert.deepEqual(JSON.parse(read('package.json')).codegenConfig.ios.modulesProvider, {NativeOther: 'Kept'});
});

test('Android: the settings the autolinked C++ build reads', () => {
  fs.mkdirSync(at('android'));
  gen.regenerate(app);
  const settings = read('android/build/generated/ts-codegen/settings.cmake');
  assert.match(settings, new RegExp(`set\\(TS_CODEGEN_MODULES_DIR "${at('native/modules')}"\\)`));
  assert.match(settings, /set\(TS_CODEGEN_SPECS_TARGET react_codegen_AppSpecs\)/);
});

test('iOS: a spec changed since pod install is reported', () => {
  gen.regenerate(app);
  assert.match(gen.podInstallProblem(app), /hasn't run/);
  gen.writePodInstallStamp(app);
  assert.equal(gen.podInstallProblem(app), null);
  write('typed-specs/NativeShop.ts', SPEC.replace('fetchOrder(id: string)', 'fetchOrder(id: string, fresh: boolean)'));
  gen.regenerate(app);
  assert.match(gen.podInstallProblem(app), /spec changed since the last pod install/);
});

test('leftovers of the manual setup are found', () => {
  write('ios/Podfile', "require_relative '../node_modules/ts-codegen/tools/rn/ts_codegen'\nts_codegen_generate!(File.join(__dir__, '..'))\n");
  write('android/app/src/main/jni/OnLoad.cpp', '#include "ts_codegen_modules.h"\n');
  write('android/app/build.gradle', 'android {\n  externalNativeBuild {\n    cmake {\n      path "src/main/jni/CMakeLists.txt"\n    }\n  }\n}\n');
  const found = require('../app-config').findLeftovers(app);
  assert.deepEqual(found.map(f => `${f.file}:${f.line}`),
                   ['ios/Podfile:1', 'ios/Podfile:2', 'android/app/build.gradle:4', 'android/app/src/main/jni/OnLoad.cpp:1']);
});

test('autolinking: generates without touching stdout (the CLI prints its JSON there)', () => {
  fs.mkdirSync(at('ios'));
  setPackage(p => (p.dependencies = {'react-native': '0.80.3'}));
  const {findAppRoot, ensureGenerated} = require('../autolink');
  assert.equal(findAppRoot(at('ios')), app);
  const stdout = process.stdout.write;
  const written = [];
  process.stdout.write = chunk => {
    written.push(String(chunk));
    return true;
  };
  try {
    ensureGenerated(at('ios'));
  } finally {
    process.stdout.write = stdout;
  }
  assert.deepEqual(written, []);
  assert.ok(fs.existsSync(at('specs/NativeShop.ts')));
});

test('init: a fresh app gets its config, folders and a working example', () => {
  const fresh = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'ts-codegen-init-')));
  try {
    const put = (rel, text) => {
      fs.mkdirSync(path.dirname(path.join(fresh, rel)), {recursive: true});
      fs.writeFileSync(path.join(fresh, rel), text);
    };
    put('package.json', JSON.stringify({name: 'my-app', dependencies: {'react-native': '0.80.3'}, devDependencies: {'ts-codegen': 'file:..'}}));
    put('node_modules/react-native/package.json', JSON.stringify({name: 'react-native', version: '0.80.3'}));
    put('android/app/build.gradle', 'android {\n    namespace "com.myapp"\n}\n');
    const lines = [];
    const log = console.log;
    console.log = (...a) => lines.push(a.join(' '));
    try {
      require('../init').init(fresh);
    } finally {
      console.log = log;
    }
    const pkg = JSON.parse(fs.readFileSync(path.join(fresh, 'package.json'), 'utf8'));
    assert.deepEqual(pkg.codegenConfig, {name: 'MyAppSpecs', type: 'modules', jsSrcsDir: 'specs', android: {javaPackageName: 'com.myapp.specs'}});
    assert.deepEqual(pkg.tsCodegen, {models: 'src/native-models', specs: 'typed-specs'});
    for (const f of ['src/native-models/greeting.ts', 'typed-specs/NativeGreeter.ts', 'native/modules/GreeterModule.h',
                     'specs/NativeGreeter.ts', 'src/turbo/Greeter.ts', 'native/generated/modules/ts_codegen_register.cpp'])
      assert.ok(fs.existsSync(path.join(fresh, f)), `missing ${f}`);
    assert.ok(lines.some(l => l.includes('Next:')));
    // a second run adds nothing
    console.log = () => {};
    try {
      require('../init').init(fresh);
    } finally {
      console.log = log;
    }
    assert.deepEqual(JSON.parse(fs.readFileSync(path.join(fresh, 'package.json'), 'utf8')), pkg);
  } finally {
    fs.rmSync(fresh, {recursive: true, force: true});
  }
});
