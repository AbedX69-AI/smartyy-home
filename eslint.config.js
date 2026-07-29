/**
 * ESLint flat config — covers the Express admin panel, the Expo phone app,
 * and the plain-browser website scripts.
 *
 * Each of those runs in a different environment with different globals, so
 * they get separate blocks rather than one permissive union: a `window`
 * reference in server code should be an error, not silently allowed because
 * the browser block permitted it somewhere else.
 *
 * Run:  npx eslint .
 * Fix:  npx eslint . --fix
 */
'use strict';

const js = require('@eslint/js');

/** Rules applied everywhere, regardless of runtime. */
const commonRules = {
    ...js.configs.recommended.rules,

    // Correctness
    eqeqeq: ['error', 'always', { null: 'ignore' }],
    'no-var': 'error',
    'prefer-const': 'error',
    'no-implicit-coercion': 'warn',

    // An unused argument is often a signal the signature changed; an unused
    // variable is usually dead code. Both are worth seeing, but a leading
    // underscore is the conventional way to say "deliberately unused".
    'no-unused-vars': [
        'error',
        {
            argsIgnorePattern: '^_',
            varsIgnorePattern: '^_',
            caughtErrorsIgnorePattern: '^_',
        },
    ],

    // Promises
    'no-async-promise-executor': 'error',
    'require-atomic-updates': 'warn',

    // Style handled by prettier; only keep the rules prettier cannot express.
    'no-console': 'off', // this is a server and a set of CLI tools
};

module.exports = [
    {
        ignores: ['**/node_modules/**', '**/build/**', '**/.expo/**', 'website/assets/vendor/**'],
    },

    // ── Node: admin panel server, tools, tests ──────────────────────────────
    {
        files: ['admin-panel/**/*.js'],
        languageOptions: {
            ecmaVersion: 2023,
            sourceType: 'commonjs',
            globals: {
                require: 'readonly',
                module: 'writable',
                process: 'readonly',
                console: 'readonly',
                __dirname: 'readonly',
                __filename: 'readonly',
                Buffer: 'readonly',
                setInterval: 'readonly',
                clearInterval: 'readonly',
                setTimeout: 'readonly',
                clearTimeout: 'readonly',
                URL: 'readonly',
                fetch: 'readonly',
                AbortSignal: 'readonly',
            },
        },
        rules: commonRules,
    },

    // ── Node build scripts that happen to live under phone-app/ ─────────────
    // These run under plain Node, not the RN runtime, so they need Node
    // globals rather than __DEV__ and friends.
    {
        files: ['phone-app/scripts/**/*.js'],
        languageOptions: {
            ecmaVersion: 2023,
            sourceType: 'commonjs',
            globals: {
                require: 'readonly',
                module: 'writable',
                process: 'readonly',
                console: 'readonly',
                __dirname: 'readonly',
                __filename: 'readonly',
            },
        },
        rules: commonRules,
    },

    // ── React Native / Expo phone app ───────────────────────────────────────
    {
        files: ['phone-app/**/*.js', 'phone-app/**/*.jsx'],
        ignores: ['phone-app/scripts/**'],
        languageOptions: {
            ecmaVersion: 2023,
            sourceType: 'module',
            parserOptions: { ecmaFeatures: { jsx: true } },
            globals: {
                console: 'readonly',
                fetch: 'readonly',
                setTimeout: 'readonly',
                clearTimeout: 'readonly',
                setInterval: 'readonly',
                clearInterval: 'readonly',
                WebSocket: 'readonly',
                __DEV__: 'readonly',
                process: 'readonly',
                require: 'readonly',
                module: 'writable',
                global: 'readonly',
            },
        },
        rules: {
            ...commonRules,
            // JSX components are referenced by the transform, which the base
            // no-unused-vars rule cannot see without the React plugin.
            'no-unused-vars': [
                'error',
                {
                    argsIgnorePattern: '^_',
                    varsIgnorePattern: '^(_|[A-Z])',
                    caughtErrorsIgnorePattern: '^_',
                },
            ],
        },
    },

    // ── Browser: website simulator, dashboard, MQTT bridge ──────────────────
    {
        files: ['website/**/*.js'],
        languageOptions: {
            ecmaVersion: 2023,
            sourceType: 'script',
            globals: {
                window: 'readonly',
                document: 'readonly',
                console: 'readonly',
                fetch: 'readonly',
                localStorage: 'readonly',
                location: 'readonly',
                navigator: 'readonly',
                WebSocket: 'readonly',
                setTimeout: 'readonly',
                clearTimeout: 'readonly',
                setInterval: 'readonly',
                clearInterval: 'readonly',
                requestAnimationFrame: 'readonly',
                CustomEvent: 'readonly',
                URLSearchParams: 'readonly',
                mqtt: 'readonly', // loaded from CDN
            },
        },
        rules: commonRules,
    },
];
