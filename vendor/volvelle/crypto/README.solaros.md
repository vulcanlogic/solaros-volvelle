# attermann Crypto vendoring provenance

Vendored from the Volvelle monorepo (`rns://3ea5aad068a337670f5bb8073226adb4/public/volvelle`, `vendor/Crypto`) at monorepo commit `9fe2bb5`, which pins upstream `https://github.com/attermann/Crypto` at `984dc891330986c302a86c4e312d4f5abcc28359` — the revision MicroFlo's CMake pins and microReticulum's CMake tracks. License: CryptoLib (MIT); see `LICENSE` in the tree.

The full library is vendored: the SHA-256 subset serves the MicroFlo runtime (epochs, signature hashes), and the asymmetric and AEAD primitives (Ed25519, X25519, ChaCha20-Poly1305, AES-GCM) back the Factotum layer (`factotum-like.md` §3-4: zero secret exposure outside the host). The same vendored copy compiles for ESP32 (`AESEsp32`), so the app and the spool job share one crypto stack.

This checkout never edits the vendored sources in place. A needed change is one deliberate re-vendoring act with a fresh commit from the monorepo.
