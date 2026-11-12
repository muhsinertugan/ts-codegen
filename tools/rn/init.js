// ===========================================================================
// `npx ts-codegen init [app folder] [--no-example]`: sets an app up for
// ts-codegen. Adds codegenConfig and tsCodegen to package.json, creates the
// model and spec folders with a working example (a model, a typed spec and
// its C++ module), runs the generator once, and prints what's left to do.
// Safe to run again: it only adds what's missing.
// ===========================================================================
'use strict';
const fs = require('fs');
const path = require('path');
const {fail, DEFAULTS, readPackageJson, reactNativeVersion, findLeftovers, MIN_REACT_NATIVE} = require('./app-config');

const pascal = s => s.replace(/(^|[^A-Za-z0-9]+)([A-Za-z0-9])/g, (_, __, c) => c.toUpperCase());

// The app's Android package (android/app/build.gradle namespace / applicationId).
function androidPackage(root) {
  const file = path.join(root, 'android', 'app', 'build.gradle');
  if (!fs.existsSync(file)) return null;
  const text = fs.readFileSync(file, 'utf8');
  const m = /namespace\s*=?\s*["']([\w.]+)["']/.exec(text) || /applicationId\s*=?\s*["']([\w.]+)["']/.exec(text);
  return m ? m[1] : null;
}

const EXAMPLE = {
  model: [
    'src/native-models/greeting.ts',
    `// An example model: write your data types here. ts-codegen turns them into
// C++ (and, if enabled, Kotlin and Swift) types. Delete it when you have your own.
export type Mood = 'happy' | 'calm';

export interface Greeting {
  name: string;
  mood: Mood;
  times?: number;
}
`,
  ],
  spec: [
    'typed-specs/NativeGreeter.ts',
    `// An example typed TurboModule spec: methods use your model types.
// Implemented in C++ by native/modules/GreeterModule.h; use it from JS with
//   import Greeter from './src/turbo/Greeter';
//   Greeter.greet({name: 'Ada', mood: 'happy'});
import type {TurboModule} from 'react-native';
import type {Greeting} from '../src/native-models/greeting';

export interface Spec extends TurboModule {
  greet(greeting: Greeting): string;
}
`,
  ],
  header: [
    'native/modules/GreeterModule.h',
    `#pragma once
// The example C++ TurboModule for typed-specs/NativeGreeter.ts. It receives a
// models::Greeting, generated from src/native-models/greeting.ts.
#include <string>

#include "NativeGreeter.typed.h"

namespace facebook::react
{

    class GreeterModule : public NativeGreeterTyped
    {
    public:
        using NativeGreeterTyped::NativeGreeterTyped;

        std::string greet(jsi::Runtime &rt, models::Greeting greeting) override;
    };

} // namespace facebook::react
`,
  ],
  source: [
    'native/modules/GreeterModule.cpp',
    `#include "GreeterModule.h"

namespace facebook::react
{

    std::string GreeterModule::greet(jsi::Runtime &, models::Greeting greeting)
    {
        std::string text = greeting.mood == models::Mood::Happy ? "Hello, " : "Hi, ";
        text += greeting.name;
        for (int i = 1; i < static_cast<int>(greeting.times.value_or(1)); ++i)
            text += "!";
        return text + "!";
    }

} // namespace facebook::react
`,
  ],
};

function init(root, args = []) {
  const out = (...a) => console.log(...a);
  const pkg = readPackageJson(root);
  const deps = {...pkg.dependencies, ...pkg.devDependencies};
  if (!deps['react-native'])
    fail(`${path.join(root, 'package.json')} doesn't depend on react-native: run init in your React Native app's folder.`);
  const version = reactNativeVersion(root);
  if (!version) fail('react-native isn\'t installed in this app yet: run `npm install` first.');
  if (version[0] === 0 && version[1] < MIN_REACT_NATIVE[1])
    fail(`React Native ${version.join('.')} is installed; ts-codegen needs ${MIN_REACT_NATIVE.join('.')} or newer.`);
  const todo = [];
  if (!deps['ts-codegen'])
    todo.push(`Add ts-codegen to the app so autolinking finds it: npm install --save-dev file:${path.relative(root, path.resolve(__dirname, '..', '..'))}`);

  let changed = false;
  if (!pkg.codegenConfig) {
    const name = pascal(pkg.name || path.basename(root)) + 'Specs';
    const android = androidPackage(root);
    pkg.codegenConfig = {name, type: 'modules', jsSrcsDir: 'specs', ...(android ? {android: {javaPackageName: `${android}.specs`}} : {})};
    out(`added codegenConfig (name ${name}, specs in "specs")`);
    changed = true;
  }
  if (!pkg.tsCodegen) {
    pkg.tsCodegen = {models: DEFAULTS.models, specs: DEFAULTS.specs};
    out(`added tsCodegen (models in "${DEFAULTS.models}", typed specs in "${DEFAULTS.specs}")`);
    changed = true;
  }
  if (changed) fs.writeFileSync(path.join(root, 'package.json'), JSON.stringify(pkg, null, 2) + '\n');

  const models = pkg.tsCodegen.models || DEFAULTS.models;
  const specs = pkg.tsCodegen.specs || DEFAULTS.specs;
  for (const dir of [models, specs])
    if (!fs.existsSync(path.join(root, dir))) {
      fs.mkdirSync(path.join(root, dir), {recursive: true});
      out(`created ${dir}/`);
    }

  const hasSpecs = fs.readdirSync(path.join(root, specs)).some(f => /\.tsx?$/.test(f));
  const hasModels = fs.readdirSync(path.join(root, models)).some(f => /\.tsx?$/.test(f));
  const exampleFits = models === DEFAULTS.models && specs === DEFAULTS.specs;
  if (!args.includes('--no-example') && !hasSpecs && !hasModels && exampleFits) {
    for (const [file, text] of Object.values(EXAMPLE)) {
      const full = path.join(root, file);
      if (fs.existsSync(full)) continue;
      fs.mkdirSync(path.dirname(full), {recursive: true});
      fs.writeFileSync(full, text);
      out(`created ${file}`);
    }
  }

  // generate once, so React Native's codegen finds the loose specs at pod install
  const gen = require('./generate');
  if (fs.readdirSync(path.join(root, models)).some(f => /\.tsx?$/.test(f)) || hasSpecs) {
    const r = gen.regenerate(root);
    out(`generated: ${r.inputs} input(s), ${r.changed} file(s) written`);
  } else todo.push(`Add a model to ${models}/ (or a typed spec to ${specs}/), then run: npx ts-codegen`);

  const leftovers = findLeftovers(root);
  if (leftovers.length) {
    todo.push('Remove the manual setup lines autolinking now replaces:');
    for (const l of leftovers) todo.push(`    ${l.file}:${l.line}: ${l.text}   (${l.fix})`);
  }
  if (fs.existsSync(path.join(root, 'ios'))) todo.push('iOS: cd ios && pod install');
  if (fs.existsSync(path.join(root, 'android'))) todo.push('Android: nothing to set up; build as usual');
  if (fs.existsSync(path.join(root, EXAMPLE.spec[0])))
    todo.push("Try the example: import Greeter from './src/turbo/Greeter'; Greeter.greet({name: 'Ada', mood: 'happy'})");
  todo.push('While you edit: npx ts-codegen --watch');

  out('\nNext:');
  for (const t of todo) out(t.startsWith('    ') ? t : `  - ${t}`);
}

module.exports = {init};
