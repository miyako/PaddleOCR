# Feature site

Astro and Starlight. `npm run build` writes the static site to `../docs`, which
GitHub Pages serves from the default branch. Commit `docs` together with the
sources; do not edit it by hand.

```sh
npm ci
npm run dev
npm run build
```

`scripts/sync.mjs` copies the class reference and the design document from the
repository before every build. The home page demo uses images from `tests/corpus`
and the unedited output of `paddle-ocr` for them (`src/data/samples.json`).
