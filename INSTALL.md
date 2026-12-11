# BUILD INSTRUCTIONS

Refer to the [Wiki](https://github.com/ossia/score/wiki).

## Optional build settings for Discover providers

- `-DSCORE_FREESOUND_CLIENT_ID=<id>`: registered Freesound public OAuth client ID (redirect `http://127.0.0.1:17843/freesound/callback`; never a client secret). Users can also enter one in **Settings → Library → Freesound**.
- `-DSCORE_CATALOG_HTTPS_BASE=https://…/` and `-DSCORE_CATALOG_PUBLIC_KEYS=<hex>[,<hex>…]`: enable signed remote catalog updates (requires OpenSSL; keys are 64-digit lowercase hex Ed25519 public keys). Leave both empty for the offline catalog only.
- Runtime environment variables `SCORE_UNSPLASH_ACCESS_KEY`, `SCORE_UNSPLASH_OFFLINE_IMPORT=1`, `SCORE_PEXELS_API_KEY`, `SCORE_SHADERTOY_API_KEY` and `SCORE_DISCOVER_WEBSITE_ONLY=<host>[,<host>…]` preconfigure provider keys or make providers website-only; keys can also be entered in **Settings → Library**.
