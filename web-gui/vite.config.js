import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';

const apiProxy = {
  '/api': {
    target: 'https://localhost:8443',
    changeOrigin: true,
    secure: false, // Accepts self-signed dev cert from `.run/cert.pem`
    rewrite: (path) => path.replace(/^\/api/, ''),
  },
};

export default defineConfig({
  base: '/line-editor/',
  plugins: [react()],
  server: {
    proxy: apiProxy,
  },
  preview: {
    proxy: apiProxy,
  },
});
