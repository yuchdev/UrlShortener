import js from '@eslint/js';
import { defineConfig, globalIgnores } from 'eslint/config';
import reactHooks from 'eslint-plugin-react-hooks';
import globals from 'globals';
import tseslint from 'typescript-eslint';

const WEB_STORAGE_MESSAGE =
  'Web storage is forbidden in the admin SPA (ADR 0004 §2).';

export default defineConfig([
  globalIgnores([
    'dist',
    'coverage',
    'test-results',
    'playwright-report',
    'blob-report',
  ]),
  {
    files: ['**/*.{ts,tsx}'],
    extends: [
      js.configs.recommended,
      tseslint.configs.strict,
      reactHooks.configs.flat.recommended,
    ],
    languageOptions: {
      ecmaVersion: 2022,
      globals: globals.browser,
    },
    rules: {
      // Session state is derived only from GET /admin/api/v1/auth/me,
      // never from web storage.
      'no-restricted-globals': [
        'error',
        { name: 'localStorage', message: WEB_STORAGE_MESSAGE },
        { name: 'sessionStorage', message: WEB_STORAGE_MESSAGE },
      ],
      'no-restricted-properties': [
        'error',
        {
          object: 'window',
          property: 'localStorage',
          message: WEB_STORAGE_MESSAGE,
        },
        {
          object: 'window',
          property: 'sessionStorage',
          message: WEB_STORAGE_MESSAGE,
        },
      ],
    },
  },
  {
    // Playwright e2e (Node side). The specs read web storage inside the
    // browser to assert that the SPA left nothing there, so the storage ban
    // that applies to application code is lifted for them.
    files: ['e2e/**/*.ts', 'playwright.config.ts'],
    languageOptions: {
      globals: { ...globals.node, ...globals.browser },
    },
    rules: {
      'no-restricted-globals': 'off',
      'no-restricted-properties': 'off',
    },
  },
  {
    files: ['eslint.config.js'],
    extends: [js.configs.recommended],
    languageOptions: { globals: globals.node },
  },
]);
