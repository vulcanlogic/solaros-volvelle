/* Factotum: the host cryptographic agent behind the synthetic factotum/
 * VFS (factotum-like.md). Zero secret exposure: private keys live in this
 * translation unit and host memory only — ROMs see opaque bytes over the
 * File device.
 * SPDX-License-Identifier: EUPL-1.2
 */
#ifndef VOLVELLE_FACTOTUM_H
#define VOLVELLE_FACTOTUM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct UxnSynthetic;

/* Creates a Factotum service rooted at the given host data directory
 * (identity + master at state/keyring/ (host-internal, SPEC.md §3)).
 * Returns NULL on allocation failure. */
void *factotum_new(const char *dataRoot);

/* Frees the service (zeroizes session buffers). */
void factotum_free(void *handle);

/* The File-device seam: registered per VM instance with
 * core_set_synthetic_fs. The UxnSynthetic vtable is owned by this module;
 * the returned pointer stays valid for the process lifetime. */
const struct UxnSynthetic *factotum_vtable(void);

/* The keyring: load-or-mint key material under the data root. These are
 * handle-free on purpose — the RRCP node daemon reads them at daemon
 * start without coupling to the per-boot Factotum service lifecycle.
 * All files persist at 0600 under the data root. Returns 0, -1 on
 * failure (unreadable root, bad material on disk). */

/* The RNS transport identity: 64 bytes (X25519 ‖ Ed25519 private key)
 * at state/keyring/identity.key — the same file the transport loads, minted
 * here if absent so there is exactly one writer. */
int factotum_keyring_identity(const char *dataRoot, uint8_t out[64]);

/* The RRCP namespace privacy salt: 32 random bytes at
 * state/keyring/ns.salt (SPEC.md §3.1 — provisioned out-of-band to peers
 * that sync the namespace). */
int factotum_keyring_salt(const char *dataRoot, uint8_t out[32]);

/* Host-facing at-rest seal/open through the aead proto's VLT1 format
 * (factotum-like.md §4.4; the context engine's §4.1 store). The caller
 * frees *out. ad is bound as additional data; NULL/0 = none. Returns 1
 * on success, 0 on failure (open also fails on foreign key, tampered
 * tag, or store-name mismatch — restore paths treat that as empty). */
int factotum_aead_seal(const char *dataRoot, const char *store,
    const uint8_t *ad, size_t adn, const uint8_t *in, size_t n,
    uint8_t **out, size_t *outn);
int factotum_aead_open(const char *dataRoot, const char *store,
    const uint8_t *ad, size_t adn, const uint8_t *in, size_t n,
    uint8_t **out, size_t *outn);

/* The owner Ed25519 seed (32 bytes): the signing half of the identity —
 * mints Dacar/RRCP grants in the self-anchored provisioning model. */
int factotum_keyring_owner_seed(const char *dataRoot, uint8_t out[32]);

#ifdef __cplusplus
}
#endif
#endif
