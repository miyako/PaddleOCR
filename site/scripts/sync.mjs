// Copies repository documents into the site, so there is one source for each.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const target = path.join(root, 'site/src/content/docs/reference');
const github = 'https://github.com/miyako/PaddleOCR/blob/main/';
// Class documents that are pages of the site.
const pages = { 'OCR.md': 'ocr', '_Process.md': 'process', '_Server.md': 'server' };
fs.mkdirSync(target, { recursive: true });
for (const [from, to, title] of [
  ['component/PaddleOCR/Documentation/Classes/OCR.md', 'ocr.md', 'cs.paddleocr.OCR'],
  ['component/PaddleOCR/Documentation/Classes/_Process.md', 'process.md', '_Process (internal)'],
  ['component/PaddleOCR/Documentation/Classes/_Server.md', 'server.md', '_Server (internal)'],
  ['DESIGN.md', 'design.md', 'Design'],
]) {
  const body = fs.readFileSync(path.join(root, from), 'utf8')
    .replace(/^# .*\n/, '')
    // Links to other repository files lead to GitHub.
    .replace(/\]\((?![a-z]+:|#)([^)]+)\)/g, (_, link) =>
      link in pages ? `](../${pages[link]}/)`
        : `](${github}${path.posix.join(path.posix.dirname(from), link)})`);
  fs.writeFileSync(path.join(target, to), `---\ntitle: ${title}\n---\n${body}`);
}
fs.writeFileSync(path.join(root, 'site/public/.nojekyll'), '');
