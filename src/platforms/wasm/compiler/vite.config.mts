import { defineConfig, type Plugin } from 'vite';
import react from '@vitejs/plugin-react';
import { cpSync, existsSync, readFileSync } from 'fs';
import { resolve } from 'path';

/**
 * Emit audio_worklet_processor.js and bundled font files into dist/ so both
 * `npm run build` and `ci/esbuild_frontend.py` satisfy the exact dist/ contract:
 *   index.html, app.js, index.css, fastled_background_worker.js,
 *   audio_worklet_processor.js, assets/fonts/...
 */
function staticRuntimeAssetsPlugin(): Plugin {
  return {
    name: 'fastled-static-runtime-assets',
    generateBundle() {
      const workletPath = resolve(__dirname, 'modules/audio/audio_worklet_processor.js');
      if (existsSync(workletPath)) {
        this.emitFile({
          type: 'asset',
          fileName: 'audio_worklet_processor.js',
          source: readFileSync(workletPath, 'utf-8'),
        });
      }
    },
    closeBundle() {
      const fontsSrc = resolve(__dirname, 'assets/fonts');
      const fontsDst = resolve(__dirname, 'dist/assets/fonts');
      if (existsSync(fontsSrc)) {
        cpSync(fontsSrc, fontsDst, { recursive: true });
      }
    },
  };
}

export default defineConfig({
  // Output is served from arbitrary relative paths like examples/Blink/fastled_js/
  base: './',

  resolve: {
    dedupe: ['three', 'react', 'react-dom'],
  },

  build: {
    outDir: 'dist',
    emptyOutDir: true,

    rollupOptions: {
      input: {
        index: resolve(__dirname, 'index.html'),
        fastled_background_worker: resolve(__dirname, 'modules/core/fastled_background_worker.ts'),
      },
      output: {
        // Stable asset names — ci/wasm_build.py and FastLED/cli reference them directly
        entryFileNames: (chunkInfo) =>
          chunkInfo.name === 'index' ? 'app.js' : '[name].js',
        chunkFileNames: '[name].js',
        assetFileNames: (assetInfo) => {
          if (assetInfo.names?.some((n) => /\.(ttf|woff2?|eot|otf)$/i.test(n))) {
            return 'assets/fonts/[name][extname]';
          }
          return '[name][extname]';
        },
      },
    },

    minify: 'esbuild',
    sourcemap: true,
    target: 'es2021',
  },

  plugins: [react(), staticRuntimeAssetsPlugin()],

  root: '.',
  publicDir: false,
});
