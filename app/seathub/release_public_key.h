#pragma once

// REL-06: the Ed25519 public key the RentaPC client verifies release rows with.
//
// The matching private key lives only in Infisical, project `rentapc-secrets`, environment
// `release`, folder `/ci/release-client`, name `RELEASE_CLIENT_SIGNING_KEY`; it is never in this
// repository, a build, an installer or a log. Rotation is described in FORK-CHANGES.md under
// "REL-06 release-row signature": generate a new key, ship a client release that accepts both
// keys, then remove the old key.
//
// Generated 2026-11-29 from the key above; the public half is not a secret.

#define RELEASE_PUBLIC_KEY_HEX "7d6855eaa48a9e785880208285b642d08ffa99105b43d2be22746711c6c3af37"
