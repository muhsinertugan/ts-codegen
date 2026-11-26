// ===========================================================================
// Generation as a side effect of React Native's autolinking. The React Native
// CLI loads react-native.config.js whenever it lists the app's native
// dependencies: at `pod install` (before React Native's iOS codegen reads the
// specs) and when Gradle refreshes autolinking. Generating here means the
// loose specs exist by the time React Native's codegen looks for them.
//
// Rules for this context: never throw (the CLI would fail with a confusing
// error), and never write to stdout (the CLI's JSON output goes there and is
// parsed by the Podfile and Gradle).
// ===========================================================================
'use strict';
const fs = require('fs');
const path = require('path');

// The React Native app the CLI runs for: the nearest folder (from the working
// directory up) whose package.json depends on react-native.
function findAppRoot(start) {
  for (let dir = path.resolve(start); ; dir = path.dirname(dir)) {
    const file = path.join(dir, 'package.json');
    if (fs.existsSync(file))
      try {
        const pkg = JSON.parse(fs.readFileSync(file, 'utf8'));
        if ({...pkg.dependencies, ...pkg.devDependencies}['react-native']) return dir;
      } catch {}
    if (path.dirname(dir) === dir) return null;
  }
}

let ran = false;

function ensureGenerated(start = process.cwd()) {
  if (ran || process.env.TS_CODEGEN_SKIP_AUTOGENERATE) return;
  ran = true;
  const root = findAppRoot(start);
  if (!root) return;
  const pkg = JSON.parse(fs.readFileSync(path.join(root, 'package.json'), 'utf8'));
  if (!pkg.tsCodegen && !pkg.codegenConfig) {
    process.stderr.write('ts-codegen: not set up in this app yet; run `npx ts-codegen init`\n');
    return;
  }
  const log = console.log;
  console.log = (...a) => process.stderr.write(a.join(' ') + '\n'); // keep stdout for the CLI's JSON
  try {
    const gen = require('./generate');
    const r = gen.regenerate(root);
    if (r.changed) process.stderr.write(`ts-codegen: ${r.changed} file(s) updated\n`);
  } catch (e) {
    // reported again, and fatally, by the build step; here it would only break the CLI
    process.stderr.write(`ts-codegen: ${e instanceof Error ? e.message : String(e)}\n`);
  } finally {
    console.log = log;
  }
}

module.exports = {ensureGenerated, findAppRoot};
