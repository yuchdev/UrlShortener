import react from '@vitejs/plugin-react';
import { defineConfig } from 'vitest/config';

// Unit/component test setup. Kept separate from vite.config.ts so the
// Tailwind plugin and the `/admin/` base do not affect the jsdom run.
// HTTP is mocked with MSW (src/test/msw/, started in setupTests.ts).
export default defineConfig({
  plugins: [react()],
  test: {
    environment: 'jsdom',
    setupFiles: ['./src/test/setupTests.ts'],
    include: ['src/**/*.test.{ts,tsx}'],
    css: false,
    restoreMocks: true,
    // Above the 5 s async-query timeout set in setupTests.ts, so a slow
    // query fails with its own message rather than a bare test timeout.
    testTimeout: 15000,
  },
});
