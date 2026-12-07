import { defineConfig } from 'vitest/config';

// Unit test setup. Kept separate from vite.config.ts so the library build
// options do not affect the jsdom run. No test talks to a real server; the
// browser-level checks belong to subtask 05.
export default defineConfig({
  test: {
    environment: 'jsdom',
    include: ['src/**/*.test.ts', 'build/**/*.test.ts'],
    restoreMocks: true,
    unstubGlobals: true,
    testTimeout: 15000,
  },
});
