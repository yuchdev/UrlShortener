import js from '@eslint/js';
import { defineConfig, globalIgnores } from 'eslint/config';
import globals from 'globals';
import tseslint from 'typescript-eslint';

const STORAGE_MESSAGE =
  'The public tracker keeps nothing in the browser (Task 06.0 D2 / T-214).';

const STORAGE_GLOBALS = [
  'localStorage',
  'sessionStorage',
  'indexedDB',
  'cookieStore',
  'caches',
];

export default defineConfig([
  globalIgnores(['dist', 'coverage']),
  {
    files: ['**/*.ts'],
    extends: [js.configs.recommended, tseslint.configs.strict],
    languageOptions: {
      ecmaVersion: 2022,
      globals: globals.browser,
    },
    rules: {
      // The fingerprint is recomputed on every page load and never stored.
      'no-restricted-globals': [
        'error',
        ...STORAGE_GLOBALS.map((name) => ({ name, message: STORAGE_MESSAGE })),
      ],
      'no-restricted-properties': [
        'error',
        ...STORAGE_GLOBALS.flatMap((property) => [
          { object: 'window', property, message: STORAGE_MESSAGE },
          { object: 'globalThis', property, message: STORAGE_MESSAGE },
        ]),
        { object: 'document', property: 'cookie', message: STORAGE_MESSAGE },
      ],
      // The first-party bundle shares nothing with the admin console.
      'no-restricted-imports': [
        'error',
        {
          patterns: [
            {
              group: ['**/admin/**'],
              message: 'The tracker imports nothing from web/admin/.',
            },
          ],
        },
      ],
    },
  },
  {
    // Tests spy on browser storage to prove the tracker never touches it,
    // so the storage ban that applies to shipped code is lifted for them.
    files: ['**/*.test.ts'],
    rules: {
      'no-restricted-globals': 'off',
      'no-restricted-properties': 'off',
    },
  },
  {
    // Node side: build plugin, its tests and the config files.
    files: ['build/**/*.ts', 'src/pin.test.ts', '*.config.ts'],
    languageOptions: {
      globals: { ...globals.node, ...globals.browser },
    },
  },
  {
    files: ['eslint.config.js'],
    extends: [js.configs.recommended],
    languageOptions: { globals: globals.node },
  },
]);
