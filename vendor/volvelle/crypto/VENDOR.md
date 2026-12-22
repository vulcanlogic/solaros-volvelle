Vendored from https://github.com/attermann/Crypto
Commit: 984dc891330986c302a86c4e312d4f5abcc28359 (the revision
MicroFlo's CMake pins; microReticulum's CMake tracks the same library)
License: see LICENSE (CryptoLib, MIT)

The full library is vendored: the SHA-256 subset serves the MicroFlo
runtime (epochs, sig hashes), and the asymmetric + AEAD primitives
(Ed25519, X25519, ChaCha20-Poly1305, AES) back the Factotum layer
(docs/factotum-like.md §3-4: zero secret exposure outside the host) and
microReticulum's transport cryptography. The attermann/Crypto stack is
also the ESP32 path (AESEsp32), so the same vendored copy compiles for
the T-Deck Max.
