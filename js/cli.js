#!/usr/bin/env node
'use strict';

const { spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');

const root = path.join(__dirname, '..');
const bin = path.join(root, 'build', 'pied');
if (!fs.existsSync(bin)) {
  console.error(`pied: the command line tool is not compiled. Run \`make\` in ${root}`);
  process.exit(1);
}
const run = spawnSync(bin, process.argv.slice(2), { stdio: 'inherit' });
process.exit(run.status ?? 1);
