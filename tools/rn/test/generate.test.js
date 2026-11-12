// ===========================================================================
// Tests for tools/rn (generate.js, watch.js) against a throwaway app:
//   node --test tools/rn/test          (also registered with ctest as ToolsRn)
// They need a CMake build of this repo (codegen_cli + the fetched nlohmann
// headers): ./build by default, or TYPED_NATIVE_BUILD_DIR.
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
  app = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'typed-native-test-')));
  write('package.json', JSON.stringify({
    name: 'TestApp',
    codegenConfig: {name: 'AppSpecs', type: 'modules', jsSrcsDir: 'specs'},
    typedNative: {kotlin: {package: 'com.example.typed'}, swift: {}},
  }, null, 2) + '\n');
  write('src/native-models/money.ts', MONEY);
  write('src/native-models/order.ts', ORDER);
  write('typed-specs/NativeShop.ts', SPEC);
});
afterEach(() => fs.rmSync(app, {recursive: true, force: true}));

test('generates models, the module and its registration; a second run changes nothing', () => {
  const first = gen.regenerate(app);
  assert.deepEqual(first.modules, ['NativeShop']);
  for (const f of [
    'native/generated/models/order.hpp', 'native/generated/models/order.bridging.hpp',
    'native/generated/models/money.hpp', 'native/generated/modules/NativeShop.typed.h',
    'native/generated/modules/typed_modules.h', 'native/generated/json/json_support.hpp',
    'native/third_party/nlohmann/json.hpp', 'native/generated/kotlin/Order.kt',
    'native/generated/swift/Order.swift', 'specs/NativeShop.ts', 'src/turbo/Shop.ts',
  ]) assert.ok(fs.existsSync(at(f)), `missing ${f}`);
  assert.match(read('native/generated/models/order.hpp'), /struct Order/);
  assert.equal(JSON.parse(read('package.json')).codegenConfig.ios.modulesProvider.NativeShop, 'NativeShopProvider');

  const second = gen.regenerate(app);
  assert.equal(second.changed, 0);
});

test('a model the generator refuses throws a TypedNativeError (no process exit)', () => {
  write('src/native-models/order.ts', ORDER.replace('note?: string', 'note?: Date'));
  assert.throws(() => gen.regenerate(app), gen.TypedNativeError);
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
               /typed-native-sources: fnv1a64=[0-9a-f]{16} src\/native-models\/order\.ts\|src\/native-models\/money\.ts/);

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
