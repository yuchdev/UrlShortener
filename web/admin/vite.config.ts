import tailwindcss from '@tailwindcss/vite';
import react from '@vitejs/plugin-react';
import { defineConfig } from 'vite';

// The SPA is served by the loopback admin listener under `/admin`
// (ADR 0004 §1): `index.html` at `/admin`, fingerprinted bundles under
// `/admin/assets/*`. `base` must therefore stay `/admin/`.
//
// The page is served under a strict CSP (`script-src 'self'; style-src
// 'self'`), so everything is emitted as external same-origin files:
// no inlined assets, no remote fonts, no runtime style injection.
export default defineConfig({
  base: '/admin/',
  plugins: [react(), tailwindcss()],
  build: {
    outDir: 'dist',
    assetsDir: 'assets',
    emptyOutDir: true,
    // Never inline assets as data: URIs; keep every asset a same-origin file.
    assetsInlineLimit: 0,
    // Vite's modulepreload polyfill is not needed for the evergreen browsers
    // an operator console targets.
    modulePreload: { polyfill: false },
  },
});
