import { defineConfig } from 'vite';

import { firstPartyBundle } from './build/first_party_bundle.ts';

// The tracker is built and tested but NOT deployed (Task 06.0 ruling D3): no
// server route serves this bundle and no public page embeds it. An operator
// who embeds it on a first-party page of their own must serve that page with
//
//   Content-Security-Policy: default-src 'none'; script-src 'self'; connect-src 'self'
//
// so the output is one self-contained classic script (no chunks, no inlined
// assets, no remote imports) that only talks to its own origin.
export default defineConfig({
  plugins: [firstPartyBundle()],
  build: {
    outDir: 'dist',
    emptyOutDir: true,
    sourcemap: false,
    lib: {
      entry: 'src/index.ts',
      name: 'UrlShortenerTracker',
      formats: ['iife'],
      fileName: () => 'tracker.js',
    },
  },
});
