// REL-06: the release row's Ed25519 signature (cicd-ops 08-01).
//
// What is proven here, and it is what T-08-01/T-08-03 care about:
//
//   * The signature covers exactly `rentapc-release-v1\n<version>\n<url>\n<sha256>` with no
//     trailing newline. The fixed prefix is domain separation: a signature over any other kind of
//     message can never pass as a release row.
//   * A valid signature verifies only with the matching key. A wrong key, a changed version, a
//     changed URL or a changed digest all fail.
//   * Every malformed input (empty, non-base64, a signature that is not 64 bytes, a key that is not
//     32 bytes) is refused and nothing crashes.
//
// The test key is RFC 8032 section 7.1's published Ed25519 test vector 1. Using a published vector
// rather than a key made up here means the module is proven against Ed25519 itself, not against its
// own signer. The last case uses a signature made by the real release key through the same
// `ReleaseSignature::verify()` and the key compiled into the app, so the two are proven to be a pair.

#include <QtTest>
#include <QByteArray>
#include <QString>

#include <openssl/evp.h>

#include "seathub/release_signature.h"

namespace {

// RFC 8032 section 7.1, test vectors 1 and 2 (seed and public key).
const char* const kSeed1 = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60";
const char* const kPublic1 = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
const char* const kPublic2 = "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c";

// The release row the tests sign: a version, the installer URL, and a SHA-256 digest. The values
// are fixed so the payload string can be asserted byte for byte.
const char* const kVersion = "0.1.41";
const char* const kUrl = "https://api.rentapc.online/downloads/client/0.1.41/RentaPC-Setup.exe";
const char* const kSha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
const char* const kOtherSha = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

QByteArray seedOf(const char* hex)
{
    return QByteArray::fromHex(QByteArray(hex));
}

QByteArray publicKeyOf(const QByteArray& seed)
{
    QByteArray raw;
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr,
                                                 reinterpret_cast<const unsigned char*>(seed.constData()),
                                                 size_t(seed.size()));
    if (key != nullptr) {
        unsigned char buffer[32] = {};
        size_t length = sizeof(buffer);
        if (EVP_PKEY_get_raw_public_key(key, buffer, &length) == 1 && length == sizeof(buffer))
            raw = QByteArray(reinterpret_cast<const char*>(buffer), int(length));
        EVP_PKEY_free(key);
    }
    return raw;
}

// One-shot Ed25519 signing with a raw 32-byte seed (EVP_SIGNATURE-ED25519: no digest, one call).
QByteArray signWithSeed(const QByteArray& message, const QByteArray& seed)
{
    QByteArray signature;
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr,
                                                 reinterpret_cast<const unsigned char*>(seed.constData()),
                                                 size_t(seed.size()));
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (key != nullptr && ctx != nullptr
        && EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key) == 1) {
        size_t length = 0;
        if (EVP_DigestSign(ctx, nullptr, &length,
                           reinterpret_cast<const unsigned char*>(message.constData()),
                           size_t(message.size())) == 1
            && length == 64) {
            signature.resize(64);
            if (EVP_DigestSign(ctx, reinterpret_cast<unsigned char*>(signature.data()), &length,
                               reinterpret_cast<const unsigned char*>(message.constData()),
                               size_t(message.size())) == 1
                && length == 64)
                signature.truncate(64);
            else
                signature.clear();
        }
    }
    if (ctx != nullptr)
        EVP_MD_CTX_free(ctx);
    if (key != nullptr)
        EVP_PKEY_free(key);
    return signature;
}

} // namespace

class TstReleaseSignature : public QObject
{
    Q_OBJECT

private slots:
    void payloadIsTheExactDomainSeparatedBytes();
    void aValidSignatureVerifies();
    void aSignatureFromAnotherKeyFails();
    void aChangedVersionFails();
    void aChangedUrlFails();
    void aChangedDigestFails();
    void aMalformedSignatureFailsWithoutCrashing();
    void aMalformedPublicKeyFailsWithoutCrashing();
    void aSignatureThatIsNotStrictBase64Fails();
    void aNonHexDigestIsRefused();
    void isSha256HexIsExactlySixtyFourHexCharacters();
    void theRealReleaseKeyVerifiesItsOwnSignature();
};

void TstReleaseSignature::payloadIsTheExactDomainSeparatedBytes()
{
    const QByteArray expected =
        QByteArray("rentapc-release-v1\n") + kVersion + "\n" + kUrl + "\n" + kSha;
    QCOMPARE(ReleaseSignature::payload(kVersion, kUrl, kSha), expected);
    // No trailing newline: the signature is over these bytes and nothing else.
    QVERIFY(!expected.endsWith('\n'));
    // The digest is carried lower-case, so a feed that publishes it upper-case signs and verifies
    // over the same bytes.
    QCOMPARE(ReleaseSignature::payload(kVersion, kUrl, QByteArray(kSha).toUpper()),
             ReleaseSignature::payload(kVersion, kUrl, kSha));
}

void TstReleaseSignature::aValidSignatureVerifies()
{
    const QByteArray seed = seedOf(kSeed1);
    const QByteArray publicKey = publicKeyOf(seed);
    QCOMPARE(publicKey, seedOf(kPublic1)); // the vector is the vector
    const QByteArray signature = signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seed);
    QCOMPARE(signature.size(), 64);

    QVERIFY(ReleaseSignature::verify(kVersion, kUrl, kSha, QString::fromLatin1(signature.toBase64()),
                                     publicKey));
    // A feed may spell the digest in upper case; the payload normalises it.
    QVERIFY(ReleaseSignature::verify(kVersion, kUrl, QByteArray(kSha).toUpper(),
                                     QString::fromLatin1(signature.toBase64()), publicKey));
}

void TstReleaseSignature::aSignatureFromAnotherKeyFails()
{
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));
    const QByteArray otherKey = seedOf(kPublic2);
    QCOMPARE(otherKey.size(), 32);
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha,
                                      QString::fromLatin1(signature.toBase64()), otherKey));
}

void TstReleaseSignature::aChangedVersionFails()
{
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));
    QVERIFY(!ReleaseSignature::verify("0.1.42", kUrl, kSha,
                                      QString::fromLatin1(signature.toBase64()), seedOf(kPublic1)));
}

void TstReleaseSignature::aChangedUrlFails()
{
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));
    QVERIFY(!ReleaseSignature::verify(kVersion, "https://evil.invalid/RentaPC-Setup.exe", kSha,
                                      QString::fromLatin1(signature.toBase64()), seedOf(kPublic1)));
}

void TstReleaseSignature::aChangedDigestFails()
{
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kOtherSha,
                                      QString::fromLatin1(signature.toBase64()), seedOf(kPublic1)));
}

void TstReleaseSignature::aMalformedSignatureFailsWithoutCrashing()
{
    const QByteArray publicKey = seedOf(kPublic1);
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));

    // Nothing at all.
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, QString(), publicKey));
    // Not base64: decodes to nothing or to garbage, never to 64 bytes.
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, QStringLiteral("!!! not base64 !!!"), publicKey));
    // A truncated and an over-long signature.
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha,
                                      QString::fromLatin1(signature.left(63).toBase64()), publicKey));
    QByteArray longer = signature;
    longer.append(char(0));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha,
                                      QString::fromLatin1(longer.toBase64()), publicKey));
    // Exactly 64 bytes of zeros: a length-valid, cryptographically invalid signature.
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha,
                                      QString::fromLatin1(QByteArray(64, '\0').toBase64()), publicKey));
}

void TstReleaseSignature::aMalformedPublicKeyFailsWithoutCrashing()
{
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));
    const QString encoded = QString::fromLatin1(signature.toBase64());
    const QByteArray good = seedOf(kPublic1);

    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, encoded, QByteArray()));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, encoded, good.left(31)));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, encoded, good + QByteArray(1, '\0')));
}

void TstReleaseSignature::aSignatureThatIsNotStrictBase64Fails()
{
    // Qt's default base64 decoder skips characters it does not recognise. A signature with junk
    // inside would therefore decode to the real 64 bytes and pass - the panel's CR-05. The module
    // must abort on any character that is not base64, not skip it.
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, kSha), seedOf(kSeed1));
    const QString encoded = QString::fromLatin1(signature.toBase64());
    const QString withJunk = encoded.left(4) + QStringLiteral("!") + encoded.mid(4);

    // This is what the default decoder does: skips the '!' and yields the signed bytes.
    QCOMPARE(QByteArray::fromBase64(withJunk.toLatin1()), signature);
    // The module must not.
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, withJunk, seedOf(kPublic1)));
}

void TstReleaseSignature::aNonHexDigestIsRefused()
{
    // A correctly signed payload over a digest that is not 64 hex characters still is not a
    // release row: the digest is compared to the actual package bytes later, and a non-hex value
    // can never equal one.
    const QString nonHex = QString(64, QLatin1Char('z'));
    const QByteArray signature =
        signWithSeed(ReleaseSignature::payload(kVersion, kUrl, nonHex), seedOf(kSeed1));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, nonHex,
                                      QString::fromLatin1(signature.toBase64()), seedOf(kPublic1)));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, QString(63, QLatin1Char('a')),
                                      QString::fromLatin1(signature.toBase64()), seedOf(kPublic1)));
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, QString(65, QLatin1Char('a')),
                                      QString::fromLatin1(signature.toBase64()), seedOf(kPublic1)));
}

void TstReleaseSignature::isSha256HexIsExactlySixtyFourHexCharacters()
{
    QVERIFY(ReleaseSignature::isSha256Hex(kSha));
    QVERIFY(ReleaseSignature::isSha256Hex(QString::fromLatin1(kSha).toUpper()));
    QVERIFY(!ReleaseSignature::isSha256Hex(QString()));
    QVERIFY(!ReleaseSignature::isSha256Hex(QStringLiteral("ba7816bf")));
    QVERIFY(!ReleaseSignature::isSha256Hex(QString(64, QLatin1Char('g'))));
    QVERIFY(!ReleaseSignature::isSha256Hex(QString::fromLatin1(kSha).left(32) + QStringLiteral(" ")
                                           + QString::fromLatin1(kSha).mid(32)));
    // The parser trims the field before asking, and only then it is acceptable.
    QVERIFY(ReleaseSignature::isSha256Hex(QStringLiteral(" ") + QString::fromLatin1(kSha)
                                          + QStringLiteral(" ")));
}

void TstReleaseSignature::theRealReleaseKeyVerifiesItsOwnSignature()
{
    // Made by the real release key (Infisical: rentapc-secrets / release / /ci/release-client,
    // RELEASE_CLIENT_SIGNING_KEY) over payload(kVersion, kUrl, kSha), by 08-01's signing script.
    // This is the one case that ties the compiled public key to the stored private key: if it
    // fails, every real feed row would be refused, so the pair itself would be wrong.
    const QString signature = QStringLiteral(
        "YUv1vt7npD2NJk9gc8ulqNsr6RRTm5Y2V0jEc6Luu2MzI8nWpAxatvwWfXt5uzw5ssyWcnT368bO8VyPDP9zAQ==");
    const QByteArray publicKey = ReleaseSignature::releasePublicKey();
    QCOMPARE(publicKey.size(), 32);
    QVERIFY(ReleaseSignature::verify(kVersion, kUrl, kSha, signature, publicKey));
    // The same signature must not pass with another key, so the case cannot pass by accident.
    QVERIFY(!ReleaseSignature::verify(kVersion, kUrl, kSha, signature, seedOf(kPublic1)));
}

QTEST_GUILESS_MAIN(TstReleaseSignature)

#include "tst_release_signature.moc"
