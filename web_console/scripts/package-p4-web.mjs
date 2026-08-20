import { createHash } from 'node:crypto';
import { mkdir, readFile, readdir, writeFile } from 'node:fs/promises';
import { gzipSync } from 'node:zlib';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const scriptDir = path.dirname(fileURLToPath(import.meta.url));
const webRoot = path.resolve(scriptDir, '..');
const distDir = path.join(webRoot, process.env.LABGUARDIAN_WEB_BUILD_DIR || 'dist');
const targetDir = path.resolve(webRoot, '..', 'components', 'cam_web', 'web_assets');

const [html, js, css] = await Promise.all([
  readFile(path.join(distDir, 'index.html')),
  readFile(path.join(distDir, 'app.js')),
  readFile(path.join(distDir, 'app.css')),
]);

const distFiles = (await readdir(distDir, { recursive: true, withFileTypes: true }))
  .filter((entry) => entry.isFile())
  .map((entry) => path.relative(distDir, path.join(entry.parentPath, entry.name)).replaceAll('\\', '/'));
const unexpectedFiles = distFiles.filter((name) => !['index.html', 'app.js', 'app.css'].includes(name));
if (unexpectedFiles.length) {
  throw new Error(`P4 has no route for additional Vite assets: ${unexpectedFiles.join(', ')}`);
}

const htmlText = html.toString('utf8');
if (!htmlText.includes('/app.js') || !htmlText.includes('/app.css')) {
  throw new Error('Vite output no longer uses the fixed /app.js and /app.css URLs');
}

const gzip = (buffer) => gzipSync(buffer, { level: 9, mtime: 0 });
const jsGz = gzip(js);
const cssGz = gzip(css);
const sha256 = (buffer) => createHash('sha256').update(buffer).digest('hex');
const cacheBustedHtml = htmlText
  .replace('/app.js', `/app.js?v=${sha256(js).slice(0, 12)}`)
  .replace('/app.css', `/app.css?v=${sha256(css).slice(0, 12)}`);
const p4Html = htmlText
  .replace('/app.js', '/app.js')
  .replace('/app.css', '/app.css');

await mkdir(targetDir, { recursive: true });
await Promise.all([
  /* Static gateway/P4 URLs keep their fixed filenames, but content-derived
   * query versions prevent browsers from reusing an older workbench bundle
   * on the PC gateway.  The ESP32-P4 embedded HTTP server uses fixed routes,
   * so its embedded index intentionally keeps plain /app.js and /app.css. */
  writeFile(path.join(distDir, 'index.html'), cacheBustedHtml),
  writeFile(path.join(targetDir, 'index.html'), p4Html),
  writeFile(path.join(targetDir, 'app.js.gz'), jsGz),
  writeFile(path.join(targetDir, 'app.css.gz'), cssGz),
  writeFile(
    path.join(targetDir, 'manifest.json'),
    `${JSON.stringify({
      generatedBy: 'web_console/scripts/package-p4-web.mjs',
      files: {
        'app.js.gz': { bytes: jsGz.length, sourceBytes: js.length, sha256: sha256(jsGz) },
        'app.css.gz': { bytes: cssGz.length, sourceBytes: css.length, sha256: sha256(cssGz) },
      },
    }, null, 2)}\n`,
  ),
]);

console.log(`P4 Web assets: JS ${js.length} -> ${jsGz.length} bytes, CSS ${css.length} -> ${cssGz.length} bytes`);
