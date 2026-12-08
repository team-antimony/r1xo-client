/// <reference path="../.astro/types.d.ts" />
/// <reference path="../worker-configuration.d.ts" />

type RuntimeSecrets = {
  TURNSTILE_SECRET?: string;
  DOWNLOAD_SIGNING_SECRET?: string;
  DOWNLOAD_TARGETS_JSON?: string;
};

type WorkerEnv = Env & RuntimeSecrets;
type Runtime = import("@astrojs/cloudflare").Runtime<WorkerEnv>;

declare namespace App {
  interface Locals extends Runtime {}
}
