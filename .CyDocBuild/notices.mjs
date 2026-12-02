import { readFile, mkdir, copyFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { dirname, join, resolve } from 'node:path';

const root = dirname(fileURLToPath(import.meta.url));
const output = resolve(root, '../Documentation/DocData/licenses');
await copyFile(join(root, 'reader.html'), resolve(root, '../Documentation/Documentation.html'));
const components = [
  ['cydoc', 'LICENSE', 'Offline reader and documentation generator'],
  ['marked', 'LICENSE.md', 'Build-time Markdown compiler'],
  ['prismjs', 'LICENSE', 'Build-time syntax highlighting'],
  ['esbuild', 'LICENSE.md', 'Build-time JavaScript bundler']
];
await mkdir(output, { recursive: true });
await copyFile(resolve(root, '../LICENSE'), join(output, 'Cyprisme.LICENSE.txt'));
await copyFile(resolve(root, '../third_party/licenses/meshoptimizer.LICENSE.md'), join(output, 'meshoptimizer.LICENSE.txt'));
await copyFile(resolve(root, '../third_party/licenses/cgltf.LICENSE.txt'), join(output, 'cgltf.LICENSE.txt'));
await copyFile(resolve(root, '../third_party/licenses/CyInsightLib.LICENSE.txt'), join(output, 'CyInsightLib.LICENSE.txt'));
const lines = ['# Documentation components', '', '| Component | Version | License | Scope |', '| --- | --- | --- | --- |'];
for (const [name, notice, scope] of components) {
  const source = join(root, 'node_modules', name);
  const pkg = JSON.parse(await readFile(join(source, 'package.json'), 'utf8'));
  if (name === 'cydoc' && pkg.version !== '0.2.0') throw new Error('CyDoc 0.2.0 is required');
  const destination = `${name}.LICENSE.txt`;
  await copyFile(join(source, notice), join(output, destination));
  lines.push(`| ${name} | ${pkg.version} | [${pkg.license}](${destination}) | ${scope} |`);
}
await writeFile(join(output, 'README.md'), lines.join('\n') + '\n');
