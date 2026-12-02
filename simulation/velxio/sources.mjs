// Shared by compile.mjs and mcp/run.mjs: the firmware sources as Velxio's compiler wants them.
// src/main.cpp becomes the .ino; src/*.cpp and include/*.h are flattened next to it; -DGARDEN_LED_PROTOTYPE=1 becomes a #define
// (the #error guard in the sources is untouched). Not byte-identical to the PlatformIO build; the sources are the same.
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

export function flattenSources(root, mainPath = join(root, 'src', 'main.cpp')) {
  const read = (p) => readFileSync(p, 'utf8');
  const files = [{ name: 'garden.ino', content: '#define GARDEN_LED_PROTOTYPE 1 // same as the PlatformIO build flag; the #error guard is untouched\n' + read(mainPath) }];
  for (const f of readdirSync(join(root, 'include')).filter((n) => n.endsWith('.h'))) files.push({ name: f, content: read(join(root, 'include', f)) });
  for (const f of readdirSync(join(root, 'src')).filter((n) => n.endsWith('.cpp') && n !== 'main.cpp')) files.push({ name: f, content: read(join(root, 'src', f)) });
  return files;
}
