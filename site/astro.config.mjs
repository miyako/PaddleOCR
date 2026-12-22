import fs from 'node:fs';
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

const grammar = JSON.parse(fs.readFileSync(new URL('./src/grammars/4d.json', import.meta.url), 'utf8'));
const github = 'https://github.com/miyako/PaddleOCR';
const site = 'https://miyako.github.io';
const base = '/PaddleOCR';

export default defineConfig({
  site,
  base,
  trailingSlash: 'always',
  outDir: '../docs',
  integrations: [
    starlight({
      title: 'PaddleOCR for 4D',
      description: 'Offline text recognition for 4D in 50 languages. Files, Blobs and Pictures in; text, positions and confidence out.',
      logo: { src: '../assets/logo.png', alt: '' },
      favicon: '/favicon.png',
      social: [{ icon: 'github', label: 'GitHub', href: github }],
      customCss: ['./src/styles/theme.css'],
      expressiveCode: { shiki: { langs: [grammar] }, defaultProps: { wrap: true } },
      sidebar: [
        { label: 'Overview', link: '/' },
        { label: 'Guide', items: ['guide/install', 'guide/tutorial', 'guide/recognize', 'guide/async', 'guide/models', 'guide/cli'] },
        { label: 'Reference', items: ['reference/ocr', 'reference/process', 'reference/server', 'reference/design'] },
      ],
    }),
  ],
});
