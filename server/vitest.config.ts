import { cloudflareTest, readD1Migrations } from '@cloudflare/vitest-plugin';
import { defineConfig } from 'vitest/config';

export default defineConfig({
  plugins: [
    cloudflareTest(async () => ({
      wrangler: { configPath: './wrangler.jsonc' },
      miniflare: {
        bindings: {
          MIGRATIONS: await readD1Migrations('./migrations'),
          HOOK_SECRET: 'test-secret',
          OWNER_EMAILS: 'owner@example.com',
          EMAIL_MODE: 'console',
          MQTT_HOST: 'broker.example.com',
        },
      },
    })),
  ],
  test: { setupFiles: ['./test/setup.ts'] },
});
