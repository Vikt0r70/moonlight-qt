#pragma once

#include <QByteArray>
#include <QString>

// REL-06: the Ed25519 signature a release row carries (D-02 of the cicd-ops sign/verify design,
// cicd-ops phase 8 plan 08-01).
//
// The update feed publishes, for each release, the version, the installer URL, the SHA-256 of the
// package the installer carries, and a `signature` field holding the base64 Ed25519 signature of
//
//     rentapc-release-v1\n<version>\n<url>\n<sha256>
//
// with no trailing newline and the digest lower-case. The fixed first line separates this message
// from every other use of the key: a signature over a different kind of message can never pass as
// a release row, and a row signed for one version, URL or digest cannot be moved to another.
//
// This is not a code-signing certificate and it does not make Windows trust the installer; it
// makes the *feed* trustworthy. A row that is unsigned, signed by another key, or changed after
// signing is refused before any download starts, so an attacker who can rewrite the feed still
// cannot name their own package.
//
// Everything here is pure: no network, no file system, no Qt object. The updater calls it, and the
// suite can call it on its own (test-first rule, S3 in AGENTS.md).
namespace ReleaseSignature {

// The exact UTF-8 bytes a release-row signature covers. `sha256` is trimmed and lower-cased so a
// feed that publishes upper-case hex signs and verifies over the same bytes.
QByteArray payload(const QString& version, const QString& url, const QString& sha256);

// True when `digest`, once trimmed, is exactly 64 hexadecimal characters. A feed row's `sha256`
// must satisfy this before it is honoured: a digest that is signed but not hex names no file.
bool isSha256Hex(const QString& digest);

// True only when `signatureBase64` is a 64-byte Ed25519 signature over payload(version, url,
// sha256) made by the private key matching `publicKeyRaw32`, a raw 32-byte public key.
// Any malformed input (not strict base64, wrong signature length, wrong key length, or a digest
// that is not 64 hex characters) returns false; it never throws and never crashes.
bool verify(const QString& version, const QString& url, const QString& sha256,
            const QString& signatureBase64, const QByteArray& publicKeyRaw32);

// The 32 raw bytes of the public key compiled into this build (release_public_key.h).
QByteArray releasePublicKey();

} // namespace ReleaseSignature
