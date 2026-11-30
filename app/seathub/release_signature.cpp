#include "release_signature.h"
#include "release_public_key.h"

#include <openssl/evp.h>

namespace {

constexpr int kSignatureBytes = 64;
constexpr int kPublicKeyBytes = 32;

} // namespace

namespace ReleaseSignature {

bool isSha256Hex(const QString& digest)
{
    const QString trimmed = digest.trimmed();
    if (trimmed.size() != 64)
        return false;
    for (const QChar c : trimmed) {
        const ushort u = c.unicode();
        const bool hex = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
        if (!hex)
            return false;
    }
    return true;
}

QByteArray payload(const QString& version, const QString& url, const QString& sha256)
{
    // Domain separation plus the three fields the signature covers. The data cannot start with
    // the fixed prefix by accident, and there is no trailing newline: the bytes are exact.
    QByteArray message("rentapc-release-v1\n");
    message += version.toUtf8();
    message += '\n';
    message += url.toUtf8();
    message += '\n';
    message += sha256.trimmed().toLower().toLatin1();
    return message;
}

bool verify(const QString& version, const QString& url, const QString& sha256,
            const QString& signatureBase64, const QByteArray& publicKeyRaw32)
{
    if (publicKeyRaw32.size() != kPublicKeyBytes)
        return false;
    // CR-05: a digest that is not exactly 64 hex characters can never equal a package's SHA-256,
    // so a row naming one is refused even when the signature over it is genuine.
    if (!isSha256Hex(sha256))
        return false;

    // Qt's default decoder skips characters it does not recognise; a signature with junk inside
    // would then decode to the real 64 bytes. Strict base64, or nothing.
    const QByteArray encoded = signatureBase64.trimmed().toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::Base64Encoding
                                                                     | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded)
        return false;
    const QByteArray signature = decoded.decoded;
    if (signature.size() != kSignatureBytes)
        return false;

    EVP_PKEY* key = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr,
        reinterpret_cast<const unsigned char*>(publicKeyRaw32.constData()),
        size_t(publicKeyRaw32.size()));
    if (key == nullptr)
        return false;

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (ctx == nullptr) {
        EVP_PKEY_free(key);
        return false;
    }

    const QByteArray message = payload(version, url, sha256);
    // Ed25519 hashes internally: the digest argument is NULL, and the whole message is signed or
    // verified in one call (EVP_SIGNATURE-ED25519 in OpenSSL's man pages).
    bool ok = false;
    if (EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1) {
        ok = EVP_DigestVerify(ctx,
                              reinterpret_cast<const unsigned char*>(signature.constData()),
                              size_t(signature.size()),
                              reinterpret_cast<const unsigned char*>(message.constData()),
                              size_t(message.size())) == 1;
    }

    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    return ok;
}

QByteArray releasePublicKey()
{
    return QByteArray::fromHex(RELEASE_PUBLIC_KEY_HEX);
}

} // namespace ReleaseSignature
