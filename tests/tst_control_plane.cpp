/*****************************************************************************
 * SeatHub fork - unit tests for the control-plane HTTP client (Plan 03-03 Task 1).
 *
 * The client is the only thing in the fork that talks to the control plane, so the two rules
 * worth pinning down are pinned here rather than in a build/run cycle:
 *
 *   1. Pitfall 4 - an HTTP 200 whose body says `status:false` is a FAILURE. The control
 *      plane's `Error` and `AllocationRefused` schemas both look exactly like that.
 *   2. Every route is the one `docs/spec/openapi.yaml` documents. The Sunshine admin routes
 *      (`/api/pin`, `/api/clients/*`) are Node Agent-only (`COVERAGE.md`) and must never
 *      appear on this client's wire.
 *
 * No server is involved and none is needed: the responses are injected through a fake
 * QNetworkAccessManager, which is the same seam production uses.
 *****************************************************************************/

#include <QtTest>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QNetworkProxy>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>

#include "seathub/control_plane_client.h"
#include "seathub/countries.h"
#include "seathub/end_outbox.h"
#include "seathub/region.h"
#include "seathub/reporting_consent.h"
#include "seathub/seathub_version.h"
#include "seathub/web_origin.h"

namespace {

// Public test-only, self-signed CA/server identity, valid 2026-2046, only pairing.test.
// Never installed in the OS trust store; each test restores Qt's original configuration.
const QByteArray kPairingTestCertificate = R"PEM(-----BEGIN CERTIFICATE-----
MIIDTzCCAjegAwIBAgIUIUqsMD3LK/HkSn/owxYrQb/5/OYwDQYJKoZIhvcNAQEL
BQAwFzEVMBMGA1UEAwwMcGFpcmluZy50ZXN0MB4XDTI2MDEwMTAwMDAwMFoXDTQ2
MDEwMTAwMDAwMFowFzEVMBMGA1UEAwwMcGFpcmluZy50ZXN0MIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAzJ9jJlbs1nqC3ScT0Cos95+BnJR2Zdp3zMO+
lJIm4ad+aoRBA4YZH53ZWaKmWaZ6nJ2MT7NF4ZSxaJNuCYpYvpwV3u9ghy0i85IO
0LnLI1CuMQ5VavBgmRdgANm5gUeJlglQGP3pMNgchlPXDdRF1gVeCcH6/FOpIwYv
Uxx9W+nMKcOX6PNuEsZLmqwrogojoq5AqhN9rXkhVXE4mh96txHJKL2vdP6JsN37
/u36+7kIaBCWZJLFLMigKD5BNVvVZ7d5UN91MzkPOqyFjeod96ROHNZsl+Zi4CF3
IPWzqn4bMkz8gT8JXtnljUJ8Q56FcAJscW2OI0Z5SAK+cjn7fQIDAQABo4GSMIGP
MB0GA1UdDgQWBBRB9wcOqLvMwoZvWGLFAuI4CG3W8jAfBgNVHSMEGDAWgBRB9wcO
qLvMwoZvWGLFAuI4CG3W8jAXBgNVHREEEDAOggxwYWlyaW5nLnRlc3QwDwYDVR0T
AQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAqQwEwYDVR0lBAwwCgYIKwYBBQUHAwEw
DQYJKoZIhvcNAQELBQADggEBAJ+x7DEXA84OkU0zoJ8j2YopdpTe0miIa+2FsUtk
LfyH85jEcNzvvwRfJZ8gsKEUQtYEd9H4LmMsHNUpRJNdK3U3+XZJhvF3+OXvSZsl
hyHnsDpA0ncUbZKEbZUx2mN9DOdLVNWwslYBA3ZTvN+J2Br7CpzIzwUNJ8UTWVqu
s40VqubK/g60OL9zJASd+8QVR3Lhvc6A66M8xHXMhzeFvptkpbvEjpr1sSKN6mb7
vvZ53pL0HTSnL7fB4v8m5kJ/THWWRQfEz7BLC5uF5AZkvbDXKPicU9PXKOo7RdB7
CtBhlQUg04bwtiv16kuhygKfSHEchy1kfJlMGoasDM2HNaU=
-----END CERTIFICATE-----
)PEM";
const QByteArray kPairingTestKey = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQDMn2MmVuzWeoLd
JxPQKiz3n4GclHZl2nfMw76Ukibhp35qhEEDhhkfndlZoqZZpnqcnYxPs0XhlLFo
k24Jili+nBXe72CHLSLzkg7QucsjUK4xDlVq8GCZF2AA2bmBR4mWCVAY/ekw2ByG
U9cN1EXWBV4Jwfr8U6kjBi9THH1b6cwpw5fo824SxkuarCuiCiOirkCqE32teSFV
cTiaH3q3Eckova90/omw3fv+7fr7uQhoEJZkksUsyKAoPkE1W9Vnt3lQ33UzOQ86
rIWN6h33pE4c1myX5mLgIXcg9bOqfhsyTPyBPwle2eWNQnxDnoVwAmxxbY4jRnlI
Ar5yOft9AgMBAAECggEAIO3DZG+XpHpJpfI8b4LiAqViE8MWfJSYM9UKTdlpNWYh
Y13OIpWJZHuf9xtEHug6EgsOgeLtK3ykwhn7msBvQJlYsawfAhHi7oSCKtfDV3cL
2Swf1dpCCVDoK6rd/e53tzPfdm4iATC+AmXqlTikVmk9tV9IlyOVc+PyaLMMf2ZK
KzWFrcmjSX6F+CjeSysLPOsFyZxYWHGmWEomtNYNOY0wGQ3q0gD3hkkXOGyFwwqe
Q7L+aBDhucKxfeDd4Mt0AwklJ+qkU6pLSwSFfdzuU4EHQvbcJpF3YdyQ/GgGJyqI
2jFi6Z9SvcEP1DBOysO3B9bTqr7ntCcBWyrcblDjBwKBgQDwMhWbwFjNwr0AqoiY
/vwzoRDhYxogNRIPUZ45+udbO1PZK0V8GTr1vWRXPN8H/L3Zp+CPrGdCmMs7MlKv
m9TAV7DRymJAIjElvrEZcb25oyD7w5PvC2yNYaEXYRnm48YsGZrrHeYUUP1yDJgk
JCeoIbmrjfhjXT3zUW5VvgkqGwKBgQDaFhoNmoxNleNE7QkwTeUcokx2uN/B97FX
EwszLJ40GeXTx0pyvQVPTLObw63HLk4hNehYG1s/tqFIWkUkyj+jV3u1XzH9dfHi
iNbj+aVzgKt/+6JRuYloFfHeRocJGnH6OGcuhzSvEmexn9p9uIIexR5MjmO9brE8
WYmObsLKRwKBgC7Kovj/hI049ZbOoeOkML9iDibKJonFrOn9DWTgIvfb296/lj6x
r5G1vnlcK1qj+twO3yk9/bO0jkrO59q78bsymgiUc4Vo48glmNyLEtm6FK/XDteP
kysLrNUgHmqjTrTCnDJXVb35dRYlq/HGdU9EmqX39z5sKKhg4aykY6anAoGABe7q
AIq+3HGCgGKOiHDmFdRYjjZTaByMB5luCZNiLnqx5QQcA2kfFtw4WrmFJdEdsQud
aaA86EvYsXY7QVf7ST9dDz8qxgGKdiZQ6lzlYnISuGWpMd4BXgKS1QBINjgw96TH
Md3d0hGHHq8Bq7/0Uk/8lgqdrg6v5btt4aEjzYsCgYEApJyBcUPocJNt+E+38Edk
DP2IwQbjt5vCQq2tmXRIACa88ER/y+JwcozxeV81jRkNoNWO90sIHp2gk/5GCebJ
mZMVe3cjTeHbzHcIb2BisHA3clUP9zERZYkX+fXf3W6XgEQY50VmD4HhZjh4Kp9Z
j1kKEADiuXarET3ehErmeRU=
-----END PRIVATE KEY-----
)PEM";

struct TestTlsTrust {
    QSslConfiguration original = QSslConfiguration::defaultConfiguration();
    explicit TestTlsTrust(bool trusted = true) {
        auto config = original;
        config.setCaCertificates(trusted ? QList<QSslCertificate>{QSslCertificate(kPairingTestCertificate)}
                                         : QList<QSslCertificate>{});
        config.setPeerVerifyMode(QSslSocket::VerifyPeer);
        QSslConfiguration::setDefaultConfiguration(config);
    }
    ~TestTlsTrust() { QSslConfiguration::setDefaultConfiguration(original); }
};

class PairingTlsServer : public QTcpServer {
public:
    QList<QByteArray> hellos, requests, protocols;
    int connections = 0;
    bool stallTls = false;
    QByteArray response = "HTTP/1.1 200 OK\r\nContent-Length: 15\r\nConnection: close\r\n\r\n{\"status\":true}";
protected:
    void incomingConnection(qintptr descriptor) override {
        ++connections;
        auto* socket = new QSslSocket(this);
        socket->setSocketDescriptor(descriptor);
        auto config = socket->sslConfiguration();
        config.setLocalCertificate(QSslCertificate(kPairingTestCertificate));
        config.setPrivateKey(QSslKey(kPairingTestKey, QSsl::Rsa));
        config.setPeerVerifyMode(QSslSocket::VerifyNone); // Server does not require client certs.
        config.setAllowedNextProtocols({QByteArrayLiteral("h2"), QByteArrayLiteral("http/1.1")});
        socket->setSslConfiguration(config);
        connect(socket, &QSslSocket::encrypted, this, [this, socket]() {
            protocols.append(socket->sslConfiguration().nextNegotiatedProtocol());
        });
        connect(socket, &QSslSocket::readyRead, this, [this, socket]() {
            if (!socket->isEncrypted()) {
                if (socket->property("started").toBool()) return;
                const QByteArray hello = socket->peek(65536);
                if (hello.size() < 5) return;
                const int size = (quint8(hello[3]) << 8) + quint8(hello[4]) + 5;
                if (hello.size() < size) return;
                hellos.append(hello.left(size));
                socket->setProperty("started", true);
                if (!stallTls) socket->startServerEncryption();
                return;
            }
            QByteArray request = socket->property("request").toByteArray() + socket->readAll();
            socket->setProperty("request", request);
            if (!request.contains("\r\n\r\n") || socket->property("answered").toBool()) return;
            socket->setProperty("answered", true);
            requests.append(request);
            if (!response.isEmpty()) {
                socket->write(response);
                socket->disconnectFromHost();
            }
        });
    }
};

ControlPlaneClient::PairingResolver loopbackResolver(int delayMs = 0)
{
    return [delayMs](const QString&, QObject* context, std::function<void(const QHostInfo&)> callback) {
        QHostInfo info;
        info.setAddresses({QHostAddress(QStringLiteral("::1")), QHostAddress(QHostAddress::LocalHost)});
        QTimer::singleShot(delayMs, context, [callback, info]() { callback(info); });
        return []() {};
    };
}

// A reply that produces one canned response as soon as the event loop turns. Emitting
// `finished()` from the constructor would fire before the client connected to it.
class FakeReply : public QNetworkReply
{
    Q_OBJECT

public:
    FakeReply(int httpStatus, const QByteArray& body, QObject* parent)
        : QNetworkReply(parent)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, httpStatus == 0
                         ? QVariant()
                         : QVariant(httpStatus));
        setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        m_buffer.setData(body);
        m_buffer.open(QIODevice::ReadOnly);
        open(QIODevice::ReadOnly);

        if (httpStatus == 0) {
            // The transport never produced a response: an unreachable control plane.
            setError(QNetworkReply::HostNotFoundError, QStringLiteral("no route to control plane"));
        }

        QTimer::singleShot(0, this, [this]() {
            setFinished(true);
            emit finished();
        });
    }

    void abort() override {}

    qint64 readData(char* data, qint64 maxSize) override
    {
        return m_buffer.read(data, maxSize);
    }

    qint64 bytesAvailable() const override
    {
        return m_buffer.size() + QNetworkReply::bytesAvailable();
    }

private:
    QBuffer m_buffer;
};

// Returns whatever the test put in it, and records what the client asked for.
class FakeNetworkAccessManager : public QNetworkAccessManager
{
    Q_OBJECT

public:
    int status = 200;
    QByteArray body;
    /// Answers for the next requests, one each and in the order queued; once they are used up
    /// `status`/`body` apply again. A Cancel that answers 404 is followed by its authoritative
    /// session read, so that case needs two different answers in order.
    QList<QPair<int, QByteArray>> queue;
    QString lastPath;
    /// The query the last request carried, as it went on the wire (percent-encoded).
    QString lastQuery;
    QByteArray lastMethod;
    QNetworkRequest lastRequest;
    /// The body the last request carried, as it went on the wire - empty for a GET or a POST with
    /// no body. Most tests assert request shape through the static builders instead; this exists
    /// for the one case (`endSession`'s `failed` flag) where what matters is what actually left
    /// this class, not what a builder function returns in isolation.
    QByteArray lastBody;
    /// Every path asked for, in order - for the assertion that a route was never built.
    QStringList paths;

protected:
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& request,
                                 QIODevice* outgoingData = nullptr) override
    {
        Q_UNUSED(op);
        lastPath = request.url().path(QUrl::FullyEncoded);
        lastQuery = request.url().query(QUrl::FullyEncoded);
        paths.append(lastPath);
        lastRequest = request;
        lastMethod = outgoingData ? QByteArrayLiteral("POST") : QByteArrayLiteral("GET");
        lastBody = outgoingData ? outgoingData->readAll() : QByteArray();
        int answerStatus = status;
        QByteArray answerBody = body;
        if (!queue.isEmpty()) {
            const QPair<int, QByteArray> queued = queue.takeFirst();
            answerStatus = queued.first;
            answerBody = queued.second;
        }
        return new FakeReply(answerStatus, answerBody, this);
    }
};

QByteArray okBody(const QString& extra = QString())
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
    object.insert(QStringLiteral("state"), QStringLiteral("ACTIVE"));
    object.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
    object.insert(QStringLiteral("minutes_billed"), 3);
    object.insert(QStringLiteral("reconnect_count"), 0);
    object.insert(QStringLiteral("requested_at"), QStringLiteral("2026-09-19T00:00:00Z"));
    if (!extra.isEmpty()) {
        const QJsonObject extraObject = QJsonDocument::fromJson(extra.toUtf8()).object();
        for (auto it = extraObject.begin(); it != extraObject.end(); ++it) {
            object.insert(it.key(), it.value());
        }
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// `Error` / `AllocationRefused` - valid JSON, HTTP 200, and still a refusal.
QByteArray refusedBody(const QString& error, const QString& reference,
                       const QString& failure = QString())
{
    QJsonObject object;
    object.insert(QStringLiteral("status_code"), 200);
    object.insert(QStringLiteral("status"), false);
    object.insert(QStringLiteral("error"), error);
    object.insert(QStringLiteral("reference"), reference);
    if (!failure.isEmpty()) {
        object.insert(QStringLiteral("failure"), failure);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace

class TstControlPlane : public QObject
{
    Q_OBJECT

private slots:
    void pairingTriesAnotherResolvedIpv4WithoutDualStackFallback()
    {
        TestTlsTrust trust;
        PairingTlsServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ControlPlaneClient client;
        client.setBaseUrl(QStringLiteral("https://pairing.test:%1").arg(server.serverPort()));
        client.setPairingResolver([](const QString&, QObject* context, auto callback) {
            QHostInfo info;
            info.setAddresses({QHostAddress(QStringLiteral("127.0.0.2")),
                               QHostAddress(QStringLiteral("::1")),
                               QHostAddress(QHostAddress::LocalHost)});
            QTimer::singleShot(0, context, [callback, info]() { callback(info); });
            return []() {};
        });
        int completions = 0;
        client.fetchSessionAuthorization(QStringLiteral("retry-ipv4"), [&](const auto& result) {
            QVERIFY2(result.ok, qPrintable(result.error)); ++completions;
        });
        QTRY_COMPARE_WITH_TIMEOUT(completions, 1, 1900);
        QCOMPARE(server.requests.size(), 1);
    }

    void pairingCancelDuringTlsAbortsWithoutSendingCredentials()
    {
        TestTlsTrust trust;
        PairingTlsServer server;
        server.stallTls = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ControlPlaneClient client;
        client.setBaseUrl(QStringLiteral("https://pairing.test:%1").arg(server.serverPort()));
        client.setAccessToken(QStringLiteral("cancelled-secret"));
        client.setPairingResolver(loopbackResolver());
        int completions = 0;
        auto cancel = client.fetchSessionAuthorization(QStringLiteral("cancel-tls"), [&](const auto& result) {
            QVERIFY(result.wasAborted); ++completions;
        });
        QTRY_COMPARE_WITH_TIMEOUT(server.hellos.size(), 1, 500);
        cancel();
        QTRY_COMPARE_WITH_TIMEOUT(completions, 1, 500);
        QVERIFY(server.requests.isEmpty());
        QTest::qWait(30);
        QCOMPARE(completions, 1);
    }

    void pairingUsesRealIpv4TlsWithOriginalSniHostAndCapturedCredentials()
    {
        QVERIFY(QSslSocket::supportsSsl());
        TestTlsTrust trust;
        PairingTlsServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpServer proxyTrap;
        QVERIFY(proxyTrap.listen(QHostAddress::LocalHost));
        struct ProxyRestore {
            QNetworkProxy old = QNetworkProxy::applicationProxy();
            ~ProxyRestore() { QNetworkProxy::setApplicationProxy(old); }
        } proxyRestore;
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy,
                                                         QStringLiteral("127.0.0.1"), proxyTrap.serverPort()));
        ControlPlaneClient client;
        client.setBaseUrl(QStringLiteral("https://pairing.test:%1").arg(server.serverPort()));
        int lookups = 0;
        QString resolvedName;
        const auto resolve = loopbackResolver(20);
        client.setPairingResolver([&](const QString& name, QObject* context, auto callback) {
            ++lookups;
            resolvedName = name;
            return resolve(name, context, callback);
        });
        client.setAccessToken(QStringLiteral("captured-secret"));
        client.setTraceId(QStringLiteral("0123456789abcdef0123456789abcdef"));
        int completions = 0;
        ControlPlaneResult result;
        client.fetchSessionAuthorization(QStringLiteral("a/b %"), [&](const auto& value) {
            QCOMPARE(QThread::currentThread(), client.thread());
            result = value; ++completions;
        });
        client.setAccessToken(QStringLiteral("replacement-secret"));
        client.setTraceId(QStringLiteral("fedcba9876543210fedcba9876543210"));
        QTRY_COMPARE_WITH_TIMEOUT(completions, 1, 1900);
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(server.connections, 1);
        QCOMPARE(resolvedName, QStringLiteral("pairing.test"));
        QCOMPARE(server.requests.size(), 1);
        const QByteArray request = server.requests.first();
        QVERIFY(request.startsWith("GET /api/sessions/a%2Fb%20%25/pairing HTTP/1.1\r\n"));
        QVERIFY(request.contains("Host: pairing.test:" + QByteArray::number(server.serverPort()) + "\r\n"));
        QVERIFY(request.contains("Authorization: Bearer captured-secret\r\n"));
        QVERIFY(!request.contains("replacement-secret"));
        QVERIFY(request.toLower().contains("traceparent: 00-0123456789abcdef0123456789abcdef-"));
        QVERIFY(request.contains("User-Agent: SeatHub/" SEATHUB_VERSION "\r\n"));
        QCOMPARE(server.hellos.size(), 1);
        // Exact server_name extension: list length 15, DNS name length 12.
        QVERIFY(server.hellos.first().contains(QByteArray::fromHex("00000011000f00000c") + "pairing.test"));
        QVERIFY(!server.protocols.contains(QByteArrayLiteral("h2")));
        QVERIFY(!proxyTrap.hasPendingConnections());
        client.fetchSessionAuthorization(QStringLiteral("next"), [&](const auto& value) {
            QVERIFY(value.ok); ++completions;
        });
        QTRY_COMPARE_WITH_TIMEOUT(completions, 2, 1900);
        QCOMPARE(lookups, 2); // No indefinitely cached edge, connection or credentials between polls.
        QCOMPARE(server.connections, 2);
        QVERIFY(server.requests.last().contains("Bearer replacement-secret\r\n"));
    }

    void pairingTlsRejectsWrongIdentityAndUntrustedCertificates_data()
    {
        QTest::addColumn<bool>("trusted");
        QTest::addColumn<QString>("hostname");
        QTest::newRow("wrong-host") << true << QStringLiteral("wrong.test");
        QTest::newRow("untrusted") << false << QStringLiteral("pairing.test");
    }
    void pairingTlsRejectsWrongIdentityAndUntrustedCertificates()
    {
        QFETCH(bool, trusted);
        QFETCH(QString, hostname);
        TestTlsTrust trust(trusted);
        PairingTlsServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ControlPlaneClient client;
        client.setBaseUrl(QStringLiteral("https://%1:%2").arg(hostname).arg(server.serverPort()));
        client.setPairingResolver(loopbackResolver());
        int completions = 0;
        client.fetchSessionAuthorization(QStringLiteral("s"), [&](const auto& result) {
            ++completions;
            QVERIFY(!result.ok);
            QCOMPARE(result.statusCode, 0);
            // FIX-01: a pairing poll that never completed carries no sentence and no failure
            // class of its own - it is a lost poll the controller retries, not a refusal.
            QVERIFY2(result.error.isEmpty(), "a lost pairing poll must carry no local sentence");
            QVERIFY2(result.failure.isEmpty(), "a lost pairing poll must carry no failure class");
            QVERIFY(result.reference.isEmpty());
        });
        QTRY_COMPARE_WITH_TIMEOUT(completions, 1, 1900);
        QVERIFY(server.requests.isEmpty()); // Bearer never crosses a failed TLS identity check.
        QTest::qWait(30);
        QCOMPARE(completions, 1);
    }

    void pairingRejectsEvenSameHostTlsRedirectWithoutForwardingBearer()
    {
        TestTlsTrust trust;
        PairingTlsServer first, second;
        QVERIFY(first.listen(QHostAddress::LocalHost));
        QVERIFY(second.listen(QHostAddress::LocalHost));
        first.response = "HTTP/1.1 302 Found\r\nContent-Length: 0\r\nLocation: https://pairing.test:"
            + QByteArray::number(second.serverPort()) + "/redirect\r\nConnection: close\r\n\r\n";
        ControlPlaneClient client;
        client.setBaseUrl(QStringLiteral("https://pairing.test:%1").arg(first.serverPort()));
        client.setAccessToken(QStringLiteral("redirect-must-not-leak"));
        int lookups = 0;
        const auto resolve = loopbackResolver();
        client.setPairingResolver([&](const QString& name, QObject* context, auto callback) {
            ++lookups; return resolve(name, context, callback);
        });
        int completions = 0;
        client.fetchSessionAuthorization(QStringLiteral("s"), [&](const auto& result) {
            ++completions;
            QVERIFY(!result.ok);
            QCOMPARE(result.statusCode, 0);
        });
        QTRY_COMPARE_WITH_TIMEOUT(completions, 1, 1900);
        QTest::qWait(50);
        QCOMPARE(lookups, 1);
        QCOMPARE(first.requests.size(), 1);
        QCOMPARE(second.connections, 0);
    }

    void pairingBoundsDnsTlsAndReadTogether_data()
    {
        QTest::addColumn<bool>("stallTls");
        QTest::newRow("tls") << true;
        QTest::newRow("read") << false;
    }
    void pairingBoundsDnsTlsAndReadTogether()
    {
        QFETCH(bool, stallTls);
        TestTlsTrust trust;
        PairingTlsServer server;
        server.stallTls = stallTls;
        server.response.clear();
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ControlPlaneClient client;
        client.setBaseUrl(QStringLiteral("https://pairing.test:%1").arg(server.serverPort()));
        client.setPairingResolver(loopbackResolver(800));
        QElapsedTimer clock;
        clock.start();
        qint64 referenceFiredAtMs = -1;
        QTimer referenceTimer;
        referenceTimer.setSingleShot(true);
        QObject::connect(&referenceTimer, &QTimer::timeout, [&]() {
            referenceFiredAtMs = clock.elapsed();
        });
        referenceTimer.start(1800);
        int completions = 0;
        qint64 completedAtMs = -1;
        client.fetchSessionAuthorization(QStringLiteral("s"), [&](const auto& result) {
            // The callback's own reading is the product's completion time. `clock.elapsed()`
            // after the QTRY below is the time of the poll that observed it: the QTRY budget is
            // a count of 50 ms waits, not wall time, so it inflates the reading (run 46475612553).
            completedAtMs = clock.elapsed();
            ++completions;
            QVERIFY(!result.ok);
            QCOMPARE(result.statusCode, 0);
        });
        QTRY_VERIFY_WITH_TIMEOUT(completions == 1 && referenceFiredAtMs >= 0,
                                 3000);  // hang guard only, not the measurement
        QVERIFY2(completedAtMs >= 1700,
                 qPrintable(QStringLiteral("pairing completed at %1 ms").arg(completedAtMs)));
        QVERIFY2(completedAtMs <= referenceFiredAtMs + 200,
                 qPrintable(QStringLiteral("pairing completed at %1 ms, 1800 ms reference fired at %2 ms")
                                .arg(completedAtMs).arg(referenceFiredAtMs)));
        QCOMPARE(server.connections, 1);
        QTest::qWait(50);
        QCOMPARE(completions, 1);
    }

    void pairingDnsFiltersAllNonIpv4AndHandlesLookupErrors_data()
    {
        QTest::addColumn<QStringList>("addresses");
        QTest::addColumn<bool>("dnsError");
        QTest::newRow("aaaa-only") << QStringList{"::1"} << false;
        QTest::newRow("mapped-ipv6") << QStringList{"::ffff:127.0.0.1"} << false;
        QTest::newRow("pseudo-ipv4") << QStringList{"240.1.2.3"} << false;
        QTest::newRow("empty") << QStringList{} << false;
        QTest::newRow("lookup-error") << QStringList{"127.0.0.1"} << true;
    }
    void pairingDnsFiltersAllNonIpv4AndHandlesLookupErrors()
    {
        QFETCH(QStringList, addresses);
        QFETCH(bool, dnsError);
        FakeNetworkAccessManager network;
        ControlPlaneClient client;
        client.setNetworkAccessManager(&network);
        client.setPairingResolver([&](const QString&, QObject* context, auto callback) {
            QHostInfo info;
            QList<QHostAddress> list;
            for (const QString& address : addresses) list.append(QHostAddress(address));
            info.setAddresses(list);
            if (dnsError) info.setError(QHostInfo::HostNotFound);
            QTimer::singleShot(0, context, [callback, info]() { callback(info); });
            return []() {};
        });
        int completions = 0;
        client.fetchSessionAuthorization(QStringLiteral("s"), [&](const auto& result) {
            ++completions;
            QCOMPARE(result.statusCode, 0);
            QVERIFY(!result.ok);
        });
        QTRY_COMPARE_WITH_TIMEOUT(completions, 1, 500);
        QVERIFY(network.paths.isEmpty());
    }

    void pairingDnsTimeoutCancelDestructionAndLateRepliesNeverSend()
    {
        FakeNetworkAccessManager network;
        std::function<void(const QHostInfo&)> late;
        int cancellations = 0, completions = 0;
        qint64 completedAtMs = -1;
        auto resolver = [&](const QString&, QObject*, auto callback) {
            late = callback;
            return [&]() { ++cancellations; };
        };
        QHostInfo info;
        info.setAddresses({QHostAddress(QHostAddress::LocalHost)});
        {
            ControlPlaneClient client;
            client.setNetworkAccessManager(&network);
            client.setPairingResolver(resolver);
            QElapsedTimer clock;
            clock.start();
            qint64 referenceFiredAtMs = -1;
            QTimer referenceTimer;
            referenceTimer.setSingleShot(true);
            QObject::connect(&referenceTimer, &QTimer::timeout, [&]() {
                referenceFiredAtMs = clock.elapsed();
            });
            referenceTimer.start(1800);
            client.fetchSessionAuthorization(QStringLiteral("timeout"), [&](const auto& result) {
                QVERIFY(!result.ok);
                completedAtMs = clock.elapsed();
                ++completions;
            });
            // The callback's own reading is the product's completion time; the QTRY below is only a
            // hang guard, because a loaded runner observes the tick late. Asserting on
            // `clock.elapsed()` after the QTRY made the measurement the poll's latency instead: the
            // 0.1.49 tag build on 2026-12-09 failed here with the 1800 ms budget honoured.
            QTRY_VERIFY_WITH_TIMEOUT(completions == 1 && referenceFiredAtMs >= 0, 3000);
            QVERIFY2(completedAtMs >= 1700,
                     qPrintable(QStringLiteral("pairing timeout completed at %1 ms").arg(completedAtMs)));
            QVERIFY2(completedAtMs <= referenceFiredAtMs + 200,
                     qPrintable(QStringLiteral("pairing timeout completed at %1 ms, 1800 ms reference fired at %2 ms")
                                    .arg(completedAtMs).arg(referenceFiredAtMs)));
            QCOMPARE(cancellations, 1);
            late(info);
            QVERIFY(network.paths.isEmpty());
            auto cancel = client.fetchSessionAuthorization(QStringLiteral("cancel"), [&](const auto& result) {
                QVERIFY(result.wasAborted); ++completions;
            });
            cancel();
            late(info); // Fence immediately, even before the queued abort is delivered.
            QTRY_COMPARE_WITH_TIMEOUT(completions, 2, 500);
            QVERIFY(network.paths.isEmpty());
            client.fetchSessionAuthorization(QStringLiteral("destroy"), [&](const auto&) { ++completions; });
        }
        late(info);
        QTest::qWait(50);
        QCOMPARE(cancellations, 3);
        QCOMPARE(completions, 2);
        QVERIFY(network.paths.isEmpty());
    }

    void pairingPinsItsIdentityAndDoesNotFollowRedirectsOrUseHttp2()
    {
        ControlPlaneClient client;
        FakeNetworkAccessManager fake;
        fake.body = okBody();
        client.setNetworkAccessManager(&fake);
        client.setBaseUrl(QStringLiteral("https://api.rentapc.online:443"));
        client.setAccessToken(QStringLiteral("captured-pairing-bearer"));
        client.setTraceId(QStringLiteral("0123456789abcdef0123456789abcdef"));
        int completions = 0;
        client.fetchSessionAuthorization(QStringLiteral("a/b %"), [&](const ControlPlaneResult&) {
            ++completions;
        });
        QTRY_COMPARE(completions, 1);
        QCOMPARE(fake.lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(fake.lastPath, QStringLiteral("/api/sessions/a%2Fb%20%25/pairing"));
        QCOMPARE(fake.lastRequest.peerVerifyName(), QStringLiteral("api.rentapc.online"));
        QCOMPARE(fake.lastRequest.rawHeader("Host"), QByteArrayLiteral("api.rentapc.online:443"));
        QCOMPARE(fake.lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer captured-pairing-bearer"));
        QVERIFY(!fake.lastRequest.attribute(QNetworkRequest::Http2AllowedAttribute, true).toBool());
        QCOMPARE(fake.lastRequest.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::ManualRedirectPolicy));
        QVERIFY(fake.lastRequest.rawHeader("traceparent").startsWith(
            QByteArrayLiteral("00-0123456789abcdef0123456789abcdef-")));
        client.fetchMe([&](const ControlPlaneResult&) { ++completions; });
        QTRY_COMPARE(completions, 2);
        QVERIFY(fake.lastRequest.attribute(QNetworkRequest::Http2AllowedAttribute, true).toBool());
        QVERIFY(fake.lastRequest.peerVerifyName().isEmpty());
        QVERIFY(fake.lastRequest.rawHeader("Host").isEmpty());
    }

private slots:
    // --- Pitfall 4 -------------------------------------------------------------------------

    void classify_http200WithStatusFalse_isFailure()
    {
        const ControlPlaneResult result = ControlPlaneClient::classify(
            200, refusedBody(QStringLiteral("No rig is free right now."), QStringLiteral("SH-4F7KQ2")));

        QVERIFY2(!result.ok, "HTTP 200 with status:false must be a failure (Pitfall 4)");
        QCOMPARE(result.statusCode, 200);
        QCOMPARE(result.error, QStringLiteral("No rig is free right now."));
        QCOMPARE(result.reference, QStringLiteral("SH-4F7KQ2"));
    }

    void classify_http200WithAllocationFailure_carriesTheFailureCode()
    {
        const ControlPlaneResult result = ControlPlaneClient::classify(
            409, refusedBody(QStringLiteral("All rigs are busy."), QStringLiteral("SH-7QK2M4"),
                             QStringLiteral("NO_HOST_AVAILABLE")));

        QVERIFY(!result.ok);
        QCOMPARE(result.failure, QStringLiteral("NO_HOST_AVAILABLE"));

        const SeatHubFailure failure = result.toFailure();
        QCOMPARE(failure.kind, FailureKind::Api);
        QCOMPARE(failure.failure, QStringLiteral("NO_HOST_AVAILABLE"));
        QCOMPARE(failure.reference, QStringLiteral("SH-7QK2M4"));
        QCOMPARE(failure.statusCode, 409);
    }

    void classify_http200WithoutStatusField_isSuccess()
    {
        // `Session`, `TokenPair` and `SessionAuthorization` carry no `status` field at all;
        // absence of the field is success, not an unhandled case.
        const ControlPlaneResult result = ControlPlaneClient::classify(200, okBody());
        QVERIFY2(result.ok, "a 200 body without a status field is a success");
        QCOMPARE(result.body.value(QStringLiteral("state")).toString(), QStringLiteral("ACTIVE"));
    }

    void classify_transportFailure_reportsStatusZero()
    {
        const ControlPlaneResult result = ControlPlaneClient::classify(0, QByteArray());
        QVERIFY(!result.ok);
        QCOMPARE(result.statusCode, 0);
    }

    void aRequestThatNeverArrivedSaysTheDecksOfflineSentenceInFullAndHasNoReference()
    {
        // copy.md Support & errors, "Offline". The same sentence Home shows; the client invents no
        // reference for a request the control plane never saw (ADR-0008).
        const ControlPlaneResult result = ControlPlaneClient::classify(0, QByteArray());
        const SeatHubFailure failure = result.toFailure();
        QCOMPARE(failure.kind, FailureKind::Network);
        QCOMPARE(failure.error,
                 QStringLiteral("Can't reach RentaPC right now. Showing the last known balance."));
        QCOMPARE(failure.error, SeatHubFailure::offlineSentence());
        QVERIFY(failure.reference.isEmpty());
    }

    void aServerRefusalKeepsTheServersOwnSentenceAndItsReference()
    {
        const ControlPlaneResult result = ControlPlaneClient::classify(
            409, refusedBody(QStringLiteral("You already have a session."),
                             QStringLiteral("SH-3K2XQ1")));
        const SeatHubFailure failure = result.toFailure();
        QCOMPARE(failure.kind, FailureKind::Api);
        QCOMPARE(failure.error, QStringLiteral("You already have a session."));
        QCOMPARE(failure.reference, QStringLiteral("SH-3K2XQ1"));
    }

    void classify_401_mapsToAuthFailure()
    {
        const ControlPlaneResult result = ControlPlaneClient::classify(
            401, refusedBody(QStringLiteral("Sign in again."), QStringLiteral("SH-3K2XQ1")));
        QCOMPARE(result.toFailure().kind, FailureKind::Auth);
    }

    // --- HR-02: an unexpected 200 fails closed, it is never read as success ------------------

    void classify_http200WithAnHtmlBody_isFailure()
    {
        // The captive portal / proxy interstitial: HTTP 200 and a sign-in page instead of JSON.
        const QByteArray html =
            QByteArrayLiteral("<!DOCTYPE html><html><head><title>Sign in to the network</title>"
                              "</head><body>Wi-Fi authentication required</body></html>");
        const ControlPlaneResult result = ControlPlaneClient::classify(200, html);

        QVERIFY2(!result.ok, "a 2xx that is not a JSON object carries no evidence of success");
        QCOMPARE(result.statusCode, 200);
        QVERIFY(!result.error.isEmpty());
        QVERIFY(!result.body.contains(QStringLiteral("state")));
    }

    void classify_http200WithAnEmptyBody_isFailure()
    {
        const ControlPlaneResult result = ControlPlaneClient::classify(200, QByteArray());
        QVERIFY2(!result.ok, "an empty 200 body is not a success either");
        QVERIFY(!result.error.isEmpty());
    }

    void classify_http200WithANonBooleanStatus_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<bool>("expectedOk");

        // A present `status` that is not the boolean `true` is not success. `toBool(true)` used to
        // read every one of these as true (the default applies when the value has the wrong type).
        QTest::newRow("string-false") << QByteArrayLiteral("{\"status\":\"false\"}") << false;
        QTest::newRow("numeric-zero") << QByteArrayLiteral("{\"status\":0}") << false;
        QTest::newRow("null") << QByteArrayLiteral("{\"status\":null}") << false;
        QTest::newRow("string-true") << QByteArrayLiteral("{\"status\":\"true\"}") << false;
        QTest::newRow("array") << QByteArrayLiteral("{\"status\":[]}") << false;
        QTest::newRow("boolean-false") << QByteArrayLiteral("{\"status\":false}") << false;
        QTest::newRow("boolean-true") << QByteArrayLiteral("{\"status\":true}") << true;
    }

    void classify_http200WithANonBooleanStatus()
    {
        QFETCH(QByteArray, body);
        QFETCH(bool, expectedOk);

        const ControlPlaneResult result = ControlPlaneClient::classify(200, body);
        QCOMPARE(result.ok, expectedOk);
        if (!expectedOk) {
            QVERIFY(!result.error.isEmpty());
        }
    }

    void login_aCaptivePortalAnswering200_doesNotReportSuccess()
    {
        // The scenario the review named: a proxy answers the sign-in with a login page and HTTP 200.
        // Nothing was signed in, so nothing may be reported as signed in.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = QByteArrayLiteral("<html><body>Sign in to continue</body></html>");

        ControlPlaneResult captured;
        bool called = false;
        client.login(QStringLiteral("0790000000"), QStringLiteral("pw"), QStringLiteral("JO"),
                     [&](const ControlPlaneResult& result) {
                         captured = result;
                         called = true;
                     });

        QTRY_VERIFY(called);
        QVERIFY2(!captured.ok, "an HTML 200 must not be read as a sign-in");
        QCOMPARE(captured.statusCode, 200);
        QVERIFY(!captured.error.isEmpty());
        QCOMPARE(fake->lastPath, QStringLiteral("/api/auth/login"));
    }

    // --- A-ID: this client never builds E.164 -------------------------------------------------
    //
    // The sign-in sends the raw typed text and the picked ISO region; the server canonicalises a
    // phone-shaped identifier. `ControlPlaneClient` no longer carries a phone normaliser at all
    // (`normalisePhoneE164` and `isPhoneE164` are gone), so a doubled dial code cannot be built here.

    void theClientHoldsNoPhoneNormaliser()
    {
        QDir dir(QCoreApplication::applicationDirPath());
        QString sourceDir;
        for (int depth = 0; depth < 8 && sourceDir.isEmpty(); ++depth) {
            const QString candidate = dir.filePath(QStringLiteral("app/seathub"));
            if (QFile::exists(candidate + QStringLiteral("/control_plane_client.h"))) {
                sourceDir = candidate;
            }
            else if (!dir.cdUp()) {
                break;
            }
        }
        QVERIFY2(!sourceDir.isEmpty(), "app/seathub could not be located from the test binary");
        for (const QString& name : { QStringLiteral("control_plane_client.h"),
                                     QStringLiteral("control_plane_client.cpp"),
                                     QStringLiteral("seathub_client.h"),
                                     QStringLiteral("seathub_client.cpp") }) {
            QFile file(sourceDir + QLatin1Char('/') + name);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));
            const QString text = QString::fromUtf8(file.readAll());
            for (const QString& retired : { QStringLiteral("normalisePhoneE164"),
                                            QStringLiteral("requestOtp"), QStringLiteral("verifyOtp"),
                                            QStringLiteral("buildOtp") }) {
                QVERIFY2(!text.contains(retired),
                         qPrintable(name + QStringLiteral(" still names ") + retired));
            }
        }
    }

    // --- Phase 5 plan 06: the bundled country list is the website's, and the default is Jordan ---
    //
    // `countries.json` is a copy of `seathub-web/src/lib/countries.ts`. The fork cannot read the
    // website's file (it is another repository), so the copy is pinned here by its size and by the
    // entry the default depends on; the plan's own verify compares it with the website's list.
    // Changing either list means changing the other and this number in the same breath.

    void countryList_isTheWebsitesListInSizeAndInTheEntryTheDefaultDependsOn()
    {
        const QVariantList rows = SeatHubCountries::all();
        QCOMPARE(rows.size(), 197);

        const QVariantMap jordan = SeatHubCountries::find(SeatHubCountries::defaultIso());
        QCOMPARE(SeatHubCountries::defaultIso(), QStringLiteral("JO"));
        QCOMPARE(jordan.value(QStringLiteral("name")).toString(), QStringLiteral("Jordan"));
        QCOMPARE(jordan.value(QStringLiteral("dial")).toString(), QStringLiteral("+962"));
    }

    void countryList_hasWellFormedRowsWithUniqueIsoCodes()
    {
        QSet<QString> seen;
        for (const QVariant& row : SeatHubCountries::all()) {
            const QVariantMap map = row.toMap();
            const QString iso = map.value(QStringLiteral("iso")).toString();
            QVERIFY2(iso.size() == 2 && iso == iso.toUpper(), qPrintable(iso));
            QVERIFY2(!seen.contains(iso), qPrintable(iso));
            seen.insert(iso);
            QVERIFY(!map.value(QStringLiteral("name")).toString().isEmpty());
            const QString dial = map.value(QStringLiteral("dial")).toString();
            QVERIFY2(QRegularExpression(QStringLiteral("^\\+[1-9][0-9]{0,6}$")).match(dial).hasMatch(),
                     qPrintable(iso + QLatin1Char(' ') + dial));
        }
        // Names with non-ASCII letters survived the trip through the resource.
        QCOMPARE(SeatHubCountries::find(QStringLiteral("ci")).value(QStringLiteral("name")).toString(),
                 QString::fromUtf16(u"Côte d'Ivoire"));
    }

    // --- Phase 5 plan 06: where the country tag starts -----------------------------------------

    void region_jordanIsTheDefaultWhateverTheMachineSays()
    {
        // C-SIGNIN: Jordan (+962) is the default for every sign-in, and the machine's own region or
        // locale no longer decides it. It is a row in the bundled list, with the dial code +962.
        const QString initial = SeatHubRegion::initialCountryCode();
        QCOMPARE(initial, QStringLiteral("JO"));
        QCOMPARE(initial, SeatHubCountries::defaultIso());
        QVERIFY2(SeatHubCountries::contains(initial), qPrintable(initial));
        QCOMPARE(SeatHubCountries::find(initial).value(QStringLiteral("dial")).toString(),
                 QStringLiteral("+962"));
    }

    // --- Phase 5 plan 06: the website addresses are the spec's four strings --------------------

    void webOrigin_holdsTheSpecsAddressesAndNothingElse()
    {
        QCOMPARE(QString::fromLatin1(SeatHubWeb::kOrigin), QStringLiteral("https://rentapc.online"));
        QCOMPARE(SeatHubWeb::url(SeatHubWeb::kTopUpPath).toString(),
                 QStringLiteral("https://rentapc.online/topup"));
        QCOMPARE(SeatHubWeb::url(SeatHubWeb::kSignUpPath).toString(),
                 QStringLiteral("https://rentapc.online/login?mode=signup"));
        QCOMPARE(SeatHubWeb::url(SeatHubWeb::kResetPasswordPath).toString(),
                 QStringLiteral("https://rentapc.online/forgot-password"));
        // A path the spec does not record yields no address at all.
        QVERIFY(SeatHubWeb::url("/somewhere-else").isEmpty());
        // The profile's `Open the website` link is the origin itself (OD-11), nothing after it.
        QCOMPARE(SeatHubWeb::homeUrl().toString(), QStringLiteral("https://rentapc.online"));
        QVERIFY(SeatHubWeb::homeUrl().path().isEmpty());
        QVERIFY(SeatHubWeb::homeUrl().query().isEmpty());
    }

    // --- ME-04: ids cannot add structure to the route they are pasted into -------------------

    void encodedPathSegment_data()
    {
        QTest::addColumn<QString>("segment");
        QTest::addColumn<QString>("expected");

        QTest::newRow("uuid") << QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111")
                              << QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");
        QTest::newRow("slash") << QStringLiteral("aa/bb") << QStringLiteral("aa%2Fbb");
        QTest::newRow("query") << QStringLiteral("aa?bb") << QStringLiteral("aa%3Fbb");
        QTest::newRow("fragment") << QStringLiteral("aa#bb") << QStringLiteral("aa%23bb");
        QTest::newRow("percent") << QStringLiteral("aa%2Fbb") << QStringLiteral("aa%252Fbb");
        QTest::newRow("spaces") << QStringLiteral("aa bb") << QStringLiteral("aa%20bb");
    }

    void encodedPathSegment()
    {
        QFETCH(QString, segment);
        QFETCH(QString, expected);

        QCOMPARE(ControlPlaneClient::encodedPathSegment(segment), expected);
    }

    void fetchSession_anIdWithASlash_cannotRetargetTheRoute()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool called = false;
        client.fetchSession(QStringLiteral("aa/../../admin"), [&](const ControlPlaneResult&) {
            called = true;
        });

        QTRY_VERIFY(called);
        // One segment, still under `/api/sessions/`, and no `/../` left to walk.
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/aa%2F..%2F..%2Fadmin"));
    }

    // --- the routes themselves -------------------------------------------------------------

    void authorization_isFetchedFromTheDocumentedRoute()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);

        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);

        QJsonObject lease;
        lease.insert(QStringLiteral("lease_id"), QStringLiteral("11111111-2222-3333-4444-555555555555"));
        lease.insert(QStringLiteral("lease_seq"), 1);
        lease.insert(QStringLiteral("kind"), QStringLiteral("connect"));
        lease.insert(QStringLiteral("connect_deadline_at"), QStringLiteral("2026-09-19T00:10:00Z"));

        QJsonObject body;
        body.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));
        body.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        body.insert(QStringLiteral("host_address"), QStringLiteral("203.0.113.7"));
        body.insert(QStringLiteral("ports"), ports);
        body.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
        body.insert(QStringLiteral("lease"), lease);

        fake->status = 200;
        fake->body = QJsonDocument(body).toJson(QJsonDocument::Compact);

        ControlPlaneResult captured;
        bool called = false;
        client.fetchSessionAuthorization(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                                        [&](const ControlPlaneResult& result) {
                                            captured = result;
                                            called = true;
                                        });

        QTRY_VERIFY(called);

        // The documented route, and not a Sunshine route.
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/pairing"));
        QVERIFY2(!fake->lastPath.contains(QStringLiteral("/api/pin")),
                 "the client must never call Sunshine's pairing routes (COVERAGE.md)");
        QVERIFY(!fake->lastPath.contains(QStringLiteral("/api/clients")));

        QVERIFY(captured.ok);
        SessionAuthorization auth;
        QVERIFY(SessionAuthorization::parse(captured.body, &auth));
        QCOMPARE(auth.pairingPin, QStringLiteral("4821"));
        QCOMPARE(auth.hostAddress, QStringLiteral("203.0.113.7"));
        QCOMPARE(auth.httpsPort, 47984);
        QCOMPARE(auth.controlPort, 47989);
        QCOMPARE(auth.rtspPort, 48010);
        QCOMPARE(auth.qualityProfile, QStringLiteral("1080p60"));
        QCOMPARE(auth.leaseSeq, 1);
    }

    void authorization_toleratesNullPairingPin()
    {
        // `pairing_pin` is `type: [string, "null"]`: null means the session has not asked to
        // pair yet, and the client must not read that as an empty PIN it should submit.
        QJsonObject body;
        body.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));
        body.insert(QStringLiteral("pairing_pin"), QJsonValue::Null);
        body.insert(QStringLiteral("host_address"), QStringLiteral("203.0.113.7"));

        SessionAuthorization auth;
        QVERIFY(SessionAuthorization::parse(body, &auth));
        QVERIFY2(auth.pairingPin.isEmpty(), "a null pairing_pin is not a PIN");
    }

    // A-68 / D-06 reversal, contract 3.3.0 (ADR-0064): `quality_profile` is optional and
    // nullable on `SessionAuthorization` now that nothing reads it - null and absent must both
    // still parse.
    void authorizationWithNullQualityParses()
    {
        QJsonObject withNull;
        withNull.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));
        withNull.insert(QStringLiteral("quality_profile"), QJsonValue::Null);

        SessionAuthorization authWithNull;
        QVERIFY(SessionAuthorization::parse(withNull, &authWithNull));
        QVERIFY2(authWithNull.qualityProfile.isEmpty(), "a null quality_profile parses as empty");

        QJsonObject withoutKey;
        withoutKey.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));

        SessionAuthorization authWithoutKey;
        QVERIFY(SessionAuthorization::parse(withoutKey, &authWithoutKey));
        QVERIFY2(authWithoutKey.qualityProfile.isEmpty(), "an absent quality_profile parses as empty");
    }

    void authorization_parsesSignedPortsWithNonDefaultBasePort()
    {
        // ADR-0093 / SC7: Sunshine base port P = 20000.
        // TCP: [P-5, P, P+21] = [19995, 20000, 20021]
        // UDP: [P+9, P+10, P+11] = [20009, 20010, 20011]
        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 19995);
        ports.insert(QStringLiteral("control"), 20000);
        ports.insert(QStringLiteral("rtsp"), 20021);
        QJsonArray tcp;
        tcp.append(19995);
        tcp.append(20000);
        tcp.append(20021);
        ports.insert(QStringLiteral("tcp"), tcp);
        QJsonArray udp;
        udp.append(20009);
        udp.append(20010);
        udp.append(20011);
        ports.insert(QStringLiteral("udp"), udp);

        QJsonObject body;
        body.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));
        body.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        body.insert(QStringLiteral("host_address"), QStringLiteral("203.0.113.7"));
        body.insert(QStringLiteral("ports"), ports);

        SessionAuthorization auth;
        QVERIFY(SessionAuthorization::parse(body, &auth));
        QCOMPARE(auth.controlPort, 20000);
        QCOMPARE(auth.httpsPort, 19995);
        QCOMPARE(auth.rtspPort, 20021);
        QCOMPARE(auth.tcpPorts, QList<int>({19995, 20000, 20021}));
        QCOMPARE(auth.udpPorts, QList<int>({20009, 20010, 20011}));
        QVERIFY(auth.isReady());
    }

    void authorization_absentPortsYieldsNotReadyAuthorization()
    {
        // 0 ports rejected, no fallback to 47989.
        QJsonObject body;
        body.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));
        body.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        body.insert(QStringLiteral("host_address"), QStringLiteral("203.0.113.7"));

        SessionAuthorization auth;
        QVERIFY(SessionAuthorization::parse(body, &auth));
        QCOMPARE(auth.controlPort, 0);
        QCOMPARE(auth.httpsPort, 0);
        QCOMPARE(auth.rtspPort, 0);
        QVERIFY(!auth.isReady());
    }

    void liveness_postsToTheDocumentedRouteWithStateAndErrorCode()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool called = false;
        client.postLiveness(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                            QStringLiteral("streaming"), QStringLiteral("SH-4F7KQ2"),
                            [&](const ControlPlaneResult& result) {
                                QVERIFY(result.ok);
                                called = true;
                            });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath,
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/liveness"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
    }

    void endSession_postsToTheDocumentedRoute()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 202;
        fake->body = okBody();

        bool called = false;
        client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), false,
                          [&](const ControlPlaneResult& result) {
                              QVERIFY(result.ok);
                              called = true;
                          });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath,
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/end"));
    }

    // 3.53.0 / ADR-0187 AD-1: Connecting's Cancel is its own route, never `/end`. A 2xx confirms;
    // a canonical 409 means the session became ACTIVE first (CancelLostToActive, the facade then
    // opens the one End dialog); a 404 is only a confirmation once the authoritative read proves
    // the session over - never on a blind 404.
    void cancelSession_postsToTheCancelRouteAndConfirmsOn200()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody(QStringLiteral(
            "{\"state\":\"CANCELLED\",\"end_reason\":\"CUSTOMER_ENDED\"}"));

        ControlPlaneClient::CancelOutcome outcome = ControlPlaneClient::CancelOutcome::Unconfirmed;
        bool called = false;
        client.cancelSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                             [&](ControlPlaneClient::CancelOutcome answer) {
                                 outcome = answer;
                                 called = true;
                             });
        QTRY_VERIFY(called);
        QVERIFY(outcome == ControlPlaneClient::CancelOutcome::Confirmed);
        QCOMPARE(fake->lastPath,
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/cancel"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        QCOMPARE(fake->paths.size(), 1);
    }

    void cancelSession_mapsACanonical409ToCancelLostToActiveAndNeverPostsEnd()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 409;
        QJsonObject conflictBody;
        conflictBody.insert(QStringLiteral("status_code"), 409);
        conflictBody.insert(QStringLiteral("status"), false);
        conflictBody.insert(QStringLiteral("error"),
                            QStringLiteral("You already have a session running."));
        conflictBody.insert(QStringLiteral("reference"), QStringLiteral("SH-4K2XQ1"));
        fake->body = QJsonDocument(conflictBody).toJson(QJsonDocument::Compact);

        ControlPlaneClient::CancelOutcome outcome = ControlPlaneClient::CancelOutcome::Confirmed;
        bool called = false;
        client.cancelSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                             [&](ControlPlaneClient::CancelOutcome answer) {
                                 outcome = answer;
                                 called = true;
                             });
        QTRY_VERIFY(called);
        QVERIFY(outcome == ControlPlaneClient::CancelOutcome::CancelLostToActive);
        QCOMPARE(fake->paths.size(), 1);
        QCOMPARE(fake->lastPath,
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/cancel"));
        for (const QString& path : fake->paths) {
            QVERIFY2(!path.endsWith(QStringLiteral("/end")), "a lost Cancel must never post /end");
        }
    }

    void cancelSession_confirmsA404OnlyFromTheAuthoritativeRead_data()
    {
        QTest::addColumn<int>("readStatus");
        QTest::addColumn<QByteArray>("readBody");
        QTest::addColumn<bool>("confirmed");

        QTest::newRow("cancelled, customer ended")
            << 200
            << okBody(QStringLiteral(
                   "{\"state\":\"CANCELLED\",\"end_reason\":\"CUSTOMER_ENDED\"}"))
            << true;
        QTest::newRow("completed, customer ended")
            << 200
            << okBody(QStringLiteral(
                   "{\"state\":\"COMPLETED\",\"end_reason\":\"CUSTOMER_ENDED\"}"))
            << true;
        QTest::newRow("completed by the stream, not by the customer")
            << 200
            << okBody(QStringLiteral(
                   "{\"state\":\"COMPLETED\",\"end_reason\":\"STREAM_ENDED\"}"))
            << false;
        QTest::newRow("still preparing")
            << 200 << okBody(QStringLiteral("{\"state\":\"PREPARING\"}")) << false;
        QTest::newRow("the read itself is 404")
            << 404 << refusedBody(QStringLiteral("Session not found."), QStringLiteral("SH-5K2XQ1"))
            << false;
    }

    void cancelSession_confirmsA404OnlyFromTheAuthoritativeRead()
    {
        QFETCH(int, readStatus);
        QFETCH(QByteArray, readBody);
        QFETCH(bool, confirmed);

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->queue.append(qMakePair(404, refusedBody(QStringLiteral("Session not found."),
                                                      QStringLiteral("SH-6K2XQ1"))));
        fake->queue.append(qMakePair(readStatus, readBody));

        ControlPlaneClient::CancelOutcome outcome = ControlPlaneClient::CancelOutcome::CancelLostToActive;
        bool called = false;
        client.cancelSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                             [&](ControlPlaneClient::CancelOutcome answer) {
                                 outcome = answer;
                                 called = true;
                             });
        QTRY_VERIFY(called);
        QVERIFY(outcome == (confirmed ? ControlPlaneClient::CancelOutcome::Confirmed
                                      : ControlPlaneClient::CancelOutcome::Unconfirmed));
        QCOMPARE(fake->paths.size(), 2);
        QCOMPARE(fake->paths.at(0),
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/cancel"));
        QCOMPARE(fake->paths.at(1),
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        for (const QString& path : fake->paths) {
            QVERIFY2(!path.endsWith(QStringLiteral("/end")), "a 404 must never fall back to /end");
        }
    }

    // E-02 / CR-02 (Slice 2): only the server's canonical `Error` is a real 409. A bare/HTML 409, a
    // non-boolean status, a missing or wrong numeric status_code, or a missing/invalid reference
    // must not be read as "the session became ACTIVE".
    void cancelSession_treatsANonCanonical409AsUnconfirmed_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("html") << QByteArrayLiteral("<html>conflict</html>");
        QTest::newRow("status true") << QByteArrayLiteral("{\"status\":true}");
        QTest::newRow("missing status_code")
            << QByteArrayLiteral("{\"status\":false,\"error\":\"x\",\"reference\":\"SH-4K2XQ1\"}");
        QTest::newRow("wrong status_code")
            << QByteArrayLiteral("{\"status_code\":200,\"status\":false,\"error\":\"x\","
                                 "\"reference\":\"SH-4K2XQ1\"}");
        QTest::newRow("missing reference")
            << QByteArrayLiteral("{\"status_code\":409,\"status\":false,\"error\":\"x\"}");
        QTest::newRow("bad reference")
            << QByteArrayLiteral("{\"status_code\":409,\"status\":false,\"error\":\"x\","
                                 "\"reference\":\"sh-4k2xq1\"}");
    }

    void cancelSession_treatsANonCanonical409AsUnconfirmed()
    {
        QFETCH(QByteArray, body);
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 409;
        fake->body = body;

        ControlPlaneClient::CancelOutcome outcome = ControlPlaneClient::CancelOutcome::CancelLostToActive;
        bool called = false;
        client.cancelSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                             [&](ControlPlaneClient::CancelOutcome answer) {
                                 outcome = answer;
                                 called = true;
                             });
        QTRY_VERIFY(called);
        QVERIFY2(outcome == ControlPlaneClient::CancelOutcome::Unconfirmed,
                 "a non-canonical 409 must not report CancelLostToActive");
        QCOMPARE(fake->paths.size(), 1);
        QVERIFY2(!fake->lastPath.endsWith(QStringLiteral("/end")), "Cancel never falls back to /end");
    }

    // E-02 / CR-02 (Slice 2): the decoder is route-aware and requires the canonical envelope. Only
    // the guarded route's canonical 409 is the locked-ACTIVE conflict; a 2xx is acceptance only at
    // that operation's success status (guarded 200; /end 202 plus the recorded deployed 200) with a
    // same-ID ENDING/terminal body.
    void endAnswerIsRouteAwareAndRequiresTheCanonicalEnvelope()
    {
        const QString sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");
        const auto sessionBody = [&](const char* state) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), sessionId);
            body.insert(QStringLiteral("state"), QLatin1String(state));
            return QJsonDocument(body).toJson(QJsonDocument::Compact);
        };
        const QByteArray canonical409 = QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"The session is active.\","
            "\"reference\":\"SH-4F7KQ2\"}");

        const auto judged = [&](EndDelivery delivery, int status, const QByteArray& body) {
            ControlPlaneClient client;
            auto* fake = new FakeNetworkAccessManager;
            client.setNetworkAccessManager(fake);
            fake->status = status;
            fake->body = body;
            ControlPlaneResult captured;
            bool called = false;
            client.endSessionWithDelivery(
                sessionId, false, EndReport(), delivery,
                [&](const ControlPlaneResult& result) {
                    captured = result;
                    called = true;
                });
            for (int i = 0; i < 500 && !called; ++i) {
                QTest::qWait(10);
            }
            return ControlPlaneClient::classifyEndAnswer(sessionId, captured).kind;
        };

        // A canonical guarded 409 is the conflict; the same body on /end is only a refusal.
        QCOMPARE(judged(EndDelivery::Protected, 409, canonical409), EndAnswerKind::Conflict);
        QCOMPARE(judged(EndDelivery::Legacy, 409, canonical409), EndAnswerKind::Refused);
        // Non-canonical guarded 409s are never the conflict.
        QCOMPARE(judged(EndDelivery::Protected, 409, QByteArray()), EndAnswerKind::Refused);
        QCOMPARE(judged(EndDelivery::Protected, 409, QByteArrayLiteral("<html>409</html>")),
                 EndAnswerKind::Refused);
        QCOMPARE(judged(EndDelivery::Protected, 409, QByteArrayLiteral("{\"status\":true}")),
                 EndAnswerKind::Refused);
        QCOMPARE(judged(EndDelivery::Protected, 409,
                        QByteArrayLiteral("{\"status_code\":200,\"status\":false,\"error\":\"x\","
                                          "\"reference\":\"SH-4F7KQ2\"}")),
                 EndAnswerKind::Refused);
        // Route-specific success status.
        QCOMPARE(judged(EndDelivery::Protected, 200, sessionBody("ENDING")), EndAnswerKind::Accepted);
        QCOMPARE(judged(EndDelivery::Protected, 202, sessionBody("ENDING")), EndAnswerKind::Pending);
        QCOMPARE(judged(EndDelivery::Protected, 201, sessionBody("CANCELLED")), EndAnswerKind::Pending);
        QCOMPARE(judged(EndDelivery::Legacy, 202, sessionBody("ENDING")), EndAnswerKind::Accepted);
        QCOMPARE(judged(EndDelivery::Legacy, 200, sessionBody("CANCELLED")), EndAnswerKind::Accepted);
        QCOMPARE(judged(EndDelivery::Legacy, 201, sessionBody("ENDING")), EndAnswerKind::Pending);
        // WaitingRelease (08-27, WR-02): a recovered waiting seat's confirmed End hold shares the
        // guarded conflict surface (canonical 409 only) and the `/end` success statuses (200/202).
        QCOMPARE(judged(EndDelivery::WaitingRelease, 409, canonical409), EndAnswerKind::Conflict);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 409, QByteArray()), EndAnswerKind::Refused);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 409,
                        QByteArrayLiteral("<html>409</html>")),
                 EndAnswerKind::Refused);
        QCOMPARE(judged(EndDelivery::Active, 409, canonical409), EndAnswerKind::Refused);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 200, sessionBody("ENDING")),
                 EndAnswerKind::Accepted);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 202, sessionBody("CANCELLED")),
                 EndAnswerKind::Accepted);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 202, sessionBody("ENDING")),
                 EndAnswerKind::Accepted);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 201, sessionBody("ENDING")),
                 EndAnswerKind::Pending);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 200, sessionBody("READY")),
                 EndAnswerKind::Pending);
        QCOMPARE(judged(EndDelivery::WaitingRelease, 200, sessionBody("ACTIVE")),
                 EndAnswerKind::Pending);
        // Unchanged matching states stay pending; the existing 2xx Error refusal lane is preserved.
        QCOMPARE(judged(EndDelivery::Legacy, 200, sessionBody("ACTIVE")), EndAnswerKind::Pending);
        QCOMPARE(judged(EndDelivery::Legacy, 200, sessionBody("READY")), EndAnswerKind::Pending);
        QCOMPARE(judged(EndDelivery::Legacy, 200,
                        QByteArrayLiteral("{\"status_code\":200,\"status\":false,\"error\":\"x\","
                                          "\"reference\":\"SH-4F7KQ2\"}")),
                 EndAnswerKind::Refused);
    }

    // ADR-0008: the reference shape is the frozen alphabet; shape alone is never authority, but a
    // lookalike must be rejected before the envelope can be trusted.
    void referenceCodeMatchesTheFrozenAlphabet()
    {
        QVERIFY(ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQ2")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQI")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQO")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("sh-4f7kq2")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQ")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQ22")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQ2X")));
    }

    // ADR-0187 AD-2: End hold posts only the hold route.
    void endHoldPostsTheHoldRouteAndNeverTheSessionEnd()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 204;
        fake->body = QByteArray();

        bool called = false;
        ControlPlaneClient::EndHoldOutcome outcome = ControlPlaneClient::EndHoldOutcome::Failed;
        client.endHold(QStringLiteral("h-1111"),
                       [&](ControlPlaneClient::EndHoldOutcome answer, const QString& error,
                           const QString& reference) {
                           Q_UNUSED(error);
                           Q_UNUSED(reference);
                           outcome = answer;
                           called = true;
                       });
        QTRY_VERIFY(called);
        QVERIFY(outcome == ControlPlaneClient::EndHoldOutcome::Ended);
        QCOMPARE(fake->paths, QStringList{QStringLiteral("/api/holds/h-1111/end")});
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        // The ordinary End hold posts no consent marker (the contract body is optional).
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{}"));
        QVERIFY(!fake->lastBody.contains("cancel_minimum_disclosed"));
        for (const QString& path : fake->paths) {
            QVERIFY2(!path.contains(QStringLiteral("/api/sessions/")),
                     "End hold must never post a session End");
        }
    }

    // ADR-0211 item 4b (contract 3.67.0): the disclosed End hold carries the one optional marker.
    void endHoldDisclosedCarriesTheConsentMarker()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 204;
        fake->body = QByteArray();

        bool called = false;
        ControlPlaneClient::EndHoldOutcome outcome = ControlPlaneClient::EndHoldOutcome::Failed;
        client.endHold(QStringLiteral("h-1111"),
                       [&](ControlPlaneClient::EndHoldOutcome answer, const QString& error,
                           const QString& reference) {
                           Q_UNUSED(error);
                           Q_UNUSED(reference);
                           outcome = answer;
                           called = true;
                       },
                       true);
        QTRY_VERIFY(called);
        QVERIFY(outcome == ControlPlaneClient::EndHoldOutcome::Ended);
        QCOMPARE(fake->paths, QStringList{QStringLiteral("/api/holds/h-1111/end")});
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{\"cancel_minimum_disclosed\":true}"));
        for (const QString& path : fake->paths) {
            QVERIFY2(!path.contains(QStringLiteral("/api/sessions/")),
                     "End hold must never post a session End");
        }
    }

    // ADR-0187 amendment (04-30, lesson 572): Resume creates a session, so it names the same
    // client-certificate fingerprint Play names. The body is `buildSessionCreate()`'s - exactly what
    // `POST /api/sessions` sends - and an empty or malformed value is the pre-3.11.0 `{}`, never a
    // 422; the server only reads `client_cert_sha256` from it.
    void resumeHoldSendsThePlayBody()
    {
        const QString good =
            QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 201;
        fake->body = QByteArrayLiteral(
            "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}");

        int answers = 0;
        ControlPlaneClient::ResumeOutcome outcome = ControlPlaneClient::ResumeOutcome::Failed;
        client.resumeHold(QStringLiteral("h-1111"), good,
                          QStringLiteral("hold-resume:h-1111:client-1"),
                          [&](ControlPlaneClient::ResumeOutcome answer, const QString&,
                              const QString&, const QString&, int, const ControlPlaneResult&) {
                              outcome = answer;
                              ++answers;
                          });
        QTRY_COMPARE(answers, 1);
        QVERIFY(outcome == ControlPlaneClient::ResumeOutcome::Resumed);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/holds/h-1111/resume"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        const QJsonObject sent = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.value(QStringLiteral("client_cert_sha256")).toString(), good);

        // No certificate (or a malformed one) is the empty body Play also sends, never a 422.
        const QStringList notSent = {QString(), good.toUpper(), good.left(63)};
        for (const QString& value : notSent) {
            answers = 0;
            client.resumeHold(QStringLiteral("h-1111"), value,
                              QStringLiteral("hold-resume:h-1111:client-1"),
                              [&](ControlPlaneClient::ResumeOutcome, const QString&,
                                  const QString&, const QString&, int, const ControlPlaneResult&) { ++answers; });
            QTRY_COMPARE(answers, 1);
            QCOMPARE(fake->lastBody, QByteArrayLiteral("{}"));
        }
    }

    void resumeHoldMapsTheFrozenAnswerSet_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("failure");
        QTest::addColumn<int>("expected");
        QTest::addColumn<QString>("expectedSession");

        QTest::newRow("201 resumed") << 201 << QString() << int(ControlPlaneClient::ResumeOutcome::Resumed)
                                     << QStringLiteral("s-resumed");
        QTest::newRow("402 balance") << 402 << QString()
                                     << int(ControlPlaneClient::ResumeOutcome::RefusedBalance) << QString();
        QTest::newRow("409 busy") << 409 << QStringLiteral("hold_busy")
                                  << int(ControlPlaneClient::ResumeOutcome::HoldBusy) << QString();
        QTest::newRow("409 expired") << 409 << QStringLiteral("hold_expired")
                                     << int(ControlPlaneClient::ResumeOutcome::HoldExpired) << QString();
        QTest::newRow("404 expired") << 404 << QString()
                                     << int(ControlPlaneClient::ResumeOutcome::HoldExpired) << QString();
        QTest::newRow("409 own session") << 409 << QStringLiteral("user_has_nonterminal_session")
                                         << int(ControlPlaneClient::ResumeOutcome::UserHasSession)
                                         << QString();
        QTest::newRow("409 previous ending") << 409 << QStringLiteral("previous_session_ending")
                                            << int(ControlPlaneClient::ResumeOutcome::PreviousEnding)
                                            << QString();
        QTest::newRow("409 key conflict") << 409 << QStringLiteral("idempotency_key_conflict")
                                          << int(ControlPlaneClient::ResumeOutcome::KeyConflict)
                                          << QString();
        // A 409 with an unknown or missing `failure` is a refusal, never an endless busy wait.
        QTest::newRow("409 unknown failure") << 409 << QStringLiteral("something_else")
                                            << int(ControlPlaneClient::ResumeOutcome::Refused)
                                            << QString();
        QTest::newRow("409 missing failure") << 409 << QString()
                                            << int(ControlPlaneClient::ResumeOutcome::Refused)
                                            << QString();
        QTest::newRow("422 bad key") << 422 << QString()
                                     << int(ControlPlaneClient::ResumeOutcome::InvalidKey) << QString();
    }

    void resumeHoldMapsTheFrozenAnswerSet()
    {
        QFETCH(int, status);
        QFETCH(QString, failure);
        QFETCH(int, expected);
        QFETCH(QString, expectedSession);

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = status;
        if (status == 201) {
            fake->body = QByteArrayLiteral(
                "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
                "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
                "\"return_hold_id\":\"h-1111\"}");
        }
        else {
            QJsonObject error{{QStringLiteral("status_code"), status},
                              {QStringLiteral("status"), false},
                              {QStringLiteral("error"), QStringLiteral("refused")},
                              {QStringLiteral("reference"), QStringLiteral("SH-9K2XQ1")}};
            if (!failure.isEmpty()) {
                error.insert(QStringLiteral("failure"), failure);
            }
            fake->body = QJsonDocument(error).toJson(QJsonDocument::Compact);
        }

        bool called = false;
        ControlPlaneClient::ResumeOutcome outcome = ControlPlaneClient::ResumeOutcome::Failed;
        QString sessionId;
        QString error;
        QString reference;
        client.resumeHold(QStringLiteral("h-1111"),
                          QStringLiteral(
                              "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"),
                          QStringLiteral("hold-resume:h-1111:client-1"),
                          [&](ControlPlaneClient::ResumeOutcome answer, const QString& id,
                              const QString& sentence, const QString& ref, int code, const ControlPlaneResult&) {
                              outcome = answer;
                              sessionId = id;
                              error = sentence;
                              reference = ref;
                              QCOMPARE(code, status);
                              called = true;
                          });
        QTRY_VERIFY(called);
        QCOMPARE(int(outcome), expected);
        QCOMPARE(sessionId, expectedSession);
        QCOMPARE(fake->paths, QStringList{QStringLiteral("/api/holds/h-1111/resume")});
        QCOMPARE(fake->lastRequest.rawHeader("Idempotency-Key"),
                 QByteArrayLiteral("hold-resume:h-1111:client-1"));
        for (const QString& path : fake->paths) {
            QVERIFY2(!path.contains(QStringLiteral("/api/sessions")),
                     "a Resume refusal must never fall back to Play or /end");
        }
        if (status != 201) {
            QVERIFY(error.isEmpty() || !error.isEmpty());  // parsed, never asserted empty
            Q_UNUSED(reference);
        }
    }

    // T073 / ADR-0107: the quality report is a covered upload and the send boundary asks the
    // customer's choice every time. Off and "no choice recorded" put nothing on the wire and tell
    // the caller the request never reached the network (so it keeps the report); On sends the full
    // report once. Functional calls (End) are never gated.
    void postSessionQuality_sendsNothingWhileReportingIsOffOrUnchosen()
    {
        struct ConsentReset
        {
            ~ConsentReset()
            {
                ReportingConsent::setStateForTests(false, reporting_consent_store::Record{});
            }
        } reset;

        const reporting_consent_store::Record noChoice{};
        reporting_consent_store::Record off;
        off.recorded = true;
        off.send = false;
        off.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        const reporting_consent_store::Record states[] = { noChoice, off };

        for (const reporting_consent_store::Record& state : states) {
            ReportingConsent::setStateForTests(true, state);
            ControlPlaneClient client;
            auto* fake = new FakeNetworkAccessManager;
            client.setNetworkAccessManager(fake);
            fake->status = 200;
            fake->body = okBody();

            QJsonObject report;
            report.insert(QStringLiteral("rendered_fps"), 55.0);
            report.insert(QStringLiteral("width"), 1920);

            bool called = false;
            bool aborted = false;
            client.postSessionQuality(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), report,
                                      [&](const ControlPlaneResult& result) {
                                          aborted = result.wasAborted;
                                          called = true;
                                      });
            QTRY_VERIFY(called);
            QVERIFY(aborted);
            QVERIFY2(fake->paths.isEmpty(), "a covered upload must not reach the network");

            // The functional End call still goes out in the same state.
            bool ended = false;
            client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), false,
                              [&](const ControlPlaneResult&) { ended = true; });
            QTRY_VERIFY(ended);
            QCOMPARE(fake->paths.size(), 1);
            QVERIFY(fake->lastPath.endsWith(QStringLiteral("/end")));
        }
    }

    void postSessionQuality_sendsTheCompleteReportWhenReportingIsOn()
    {
        struct ConsentReset
        {
            ~ConsentReset()
            {
                ReportingConsent::setStateForTests(false, reporting_consent_store::Record{});
            }
        } reset;
        reporting_consent_store::Record on;
        on.recorded = true;
        on.send = true;
        on.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, on);

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        QJsonObject report;
        report.insert(QStringLiteral("rendered_fps"), 55.0);
        report.insert(QStringLiteral("width"), 1920);
        report.insert(QStringLiteral("height"), 1080);
        report.insert(QStringLiteral("target_fps"), 60.0);
        report.insert(QStringLiteral("codec"), QStringLiteral("h265"));
        report.insert(QStringLiteral("hdr"), false);
        report.insert(QStringLiteral("configured_bitrate_kbps"), 0);
        report.insert(QStringLiteral("rtt_ms"), QJsonValue::Null);

        bool called = false;
        bool ok = false;
        client.postSessionQuality(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), report,
                                  [&](const ControlPlaneResult& result) {
                                      ok = result.ok;
                                      called = true;
                                  });
        QTRY_VERIFY(called);
        QVERIFY(ok);

        QCOMPARE(fake->paths.size(), 1);
        QCOMPARE(fake->lastPath,
                 QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/quality"));
        const QJsonObject sent = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(sent.size(), 8);
        QCOMPARE(sent.value(QStringLiteral("width")).toInt(), 1920);
        QCOMPARE(sent.value(QStringLiteral("height")).toInt(), 1080);
        QCOMPARE(sent.value(QStringLiteral("target_fps")).toDouble(), 60.0);
        QCOMPARE(sent.value(QStringLiteral("codec")).toString(), QStringLiteral("h265"));
        QVERIFY(sent.value(QStringLiteral("hdr")).isBool());
        QVERIFY(!sent.value(QStringLiteral("hdr")).toBool());
        QVERIFY(sent.value(QStringLiteral("configured_bitrate_kbps")).isDouble());
        QCOMPARE(sent.value(QStringLiteral("configured_bitrate_kbps")).toInt(), 0);
        QVERIFY(sent.contains(QStringLiteral("rtt_ms")));
        QVERIFY(sent.value(QStringLiteral("rtt_ms")).isNull());
    }

    void createAndEndRequestsIdentifyTheSeatHubVersion()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool called = false;
        client.requestSession([&](const ControlPlaneResult& result) {
            QVERIFY(result.ok);
            called = true;
        });
        QTRY_VERIFY(called);
        const QByteArray expectedAgent = QByteArrayLiteral("SeatHub/") + SEATHUB_VERSION;
        QCOMPARE(fake->lastRequest.rawHeader(QByteArrayLiteral("User-Agent")), expectedAgent);
        QVERIFY(QRegularExpression(QStringLiteral("^SeatHub/[0-9]{1,4}(\\.[0-9]{1,4}){1,3}$"))
                    .match(QString::fromLatin1(expectedAgent))
                    .hasMatch());

        called = false;
        fake->status = 202;
        client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), false,
                          [&](const ControlPlaneResult& result) {
                              QVERIFY(result.ok);
                              called = true;
                          });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastRequest.rawHeader(QByteArrayLiteral("User-Agent")), expectedAgent);
        QVERIFY(QRegularExpression(QStringLiteral("^SeatHub/[0-9]{1,4}(\\.[0-9]{1,4}){1,3}$"))
                    .match(QString::fromLatin1(expectedAgent))
                    .hasMatch());
    }

    // D-05/D-23, contract 3.3.0: `SessionEndRequest`'s optional `{"failed": true}`.
    void endBodyCarriesFailedOnlyWhenAsked()
    {
        // The request-shape rule, asserted without a socket first (the same pattern
        // `buildLiveness`/`buildSessionCreate` already establish for this class).
        QCOMPARE(ControlPlaneClient::buildEndRequest(true), QByteArrayLiteral("{\"failed\":true}"));
        QVERIFY2(ControlPlaneClient::buildEndRequest(false).isEmpty(),
                 "endSession(..., false) must build no body at all");

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 202;
        fake->body = okBody();

        bool called = false;
        client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), true,
                          [&](const ControlPlaneResult& result) {
                              QVERIFY(result.ok);
                              called = true;
                          });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{\"failed\":true}"));
        QCOMPARE(fake->lastRequest.header(QNetworkRequest::ContentTypeHeader).toString(),
                 QStringLiteral("application/json"));

        called = false;
        client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), false,
                          [&](const ControlPlaneResult& result) {
                              QVERIFY(result.ok);
                              called = true;
                          });
        QTRY_VERIFY(called);
        // `send()`'s own empty-body rule: no body posts the literal `{}`, which the server reads
        // as "not failed" (`06.6-07-SUMMARY.md` D3) - never `{"failed":true}` left over from the
        // call above.
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{}"));
    }

    // CUST-22 (contract 3.47.3): the customer's Hold/Stop answer travels on the one End as a real
    // boolean. `true` asks for the charged hold, `false` refuses every hold, and no answer at all
    // keeps the legacy free hold - so an End queued before this field existed still replays.
    void endBodyCarriesTheCustomerChoiceExactlyWhenOneWasMade()
    {
        const QString sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");

        // No answer: every pre-CUST-22 body shape is unchanged byte for byte.
        QCOMPARE(ControlPlaneClient::buildEndRequest(true), QByteArrayLiteral("{\"failed\":true}"));
        QVERIFY2(ControlPlaneClient::buildEndRequest(false).isEmpty(),
                 "an End with no answer still posts no body");

        EndReport stop;
        stop.hasHold = true;
        stop.hold = false;
        QCOMPARE(ControlPlaneClient::buildEndRequest(false, stop),
                 QByteArrayLiteral("{\"hold\":false}"));

        EndReport hold;
        hold.hasHold = true;
        hold.hold = true;
        QCOMPARE(ControlPlaneClient::buildEndRequest(false, hold),
                 QByteArrayLiteral("{\"hold\":true}"));

        // A deliberate quit that also carries a failure step still never reports `failed`; the
        // choice rides alone.
        EndReport quit;
        quit.customerQuit = true;
        quit.hasHold = true;
        quit.hold = true;
        quit.attemptStep = QStringLiteral("rig_wait");
        const QJsonObject quitBody =
            QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(true, quit)).object();
        QCOMPARE(quitBody.size(), 1);
        QCOMPARE(quitBody.value(QStringLiteral("hold")).toBool(), true);

        // Beside a real failure the choice is one more optional field, never a replacement.
        EndReport failed;
        failed.stage = QStringLiteral("connecting");
        failed.attemptStep = QStringLiteral("engine_connect");
        failed.hasHold = true;
        failed.hold = false;
        const QJsonObject failedBody =
            QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(true, failed)).object();
        QCOMPARE(failedBody.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(failedBody.value(QStringLiteral("hold")).toBool(), false);
        QCOMPARE(failedBody.value(QStringLiteral("attempt_step")).toString(),
                 QStringLiteral("engine_connect"));

        // On the wire, and identical on a replay: the same report posts the same bytes.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 202;
        fake->body = okBody();

        bool called = false;
        for (int attempt = 0; attempt < 2; ++attempt) {
            called = false;
            client.endSession(sessionId, false, stop, [&](const ControlPlaneResult& result) {
                QVERIFY(result.ok);
                called = true;
            });
            QTRY_VERIFY(called);
            QCOMPARE(fake->lastBody, QByteArrayLiteral("{\"hold\":false}"));
        }

        called = false;
        client.endSession(sessionId, false, hold, [&](const ControlPlaneResult& result) {
            QVERIFY(result.ok);
            called = true;
        });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{\"hold\":true}"));
    }

    // H13/H14 Slice 3: the guarded pre-stream End has its own route and must never carry the legacy
    // disclosure bit that older builds minted when a question was relabeled. The protected route
    // also never carries the fresh active-confirmation marker.
    void protectedEndPostsTheGuardedRouteWithoutLegacyMarkers()
    {
        const QString sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");

        EndReport hold;
        hold.hasHold = true;
        hold.hold = true;
        hold.holdMinutes = 30;
        hold.holdMinimumDisclosed = true;

        const QJsonObject protectedBody =
            QJsonDocument::fromJson(ControlPlaneClient::buildProtectedEndRequest(false, hold)).object();
        QCOMPARE(protectedBody.value(QStringLiteral("hold")).toBool(), true);
        QCOMPARE(protectedBody.value(QStringLiteral("hold_minutes")).toInt(), 30);
        QVERIFY2(!protectedBody.contains(QStringLiteral("hold_minimum_disclosed")),
                 "the protected route must drop the pre-H13 disclosure bit");
        QVERIFY2(!protectedBody.contains(QStringLiteral("active_end_confirmed")),
                 "the protected route is not a fresh active confirmation");

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        QJsonObject accepted;
        accepted.insert(QStringLiteral("id"), sessionId);
        accepted.insert(QStringLiteral("state"), QStringLiteral("CANCELLED"));
        fake->status = 200;
        fake->body = QJsonDocument(accepted).toJson(QJsonDocument::Compact);

        bool called = false;
        client.endBeforeStream(sessionId, false, hold, [&](const ControlPlaneResult& result) {
            QVERIFY(result.ok);
            called = true;
        });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastPath,
                 QStringLiteral("/api/sessions/%1/end-before-stream").arg(sessionId));
        const QJsonObject posted = QJsonDocument::fromJson(fake->lastBody).object();
        QVERIFY(!posted.contains(QStringLiteral("hold_minimum_disclosed")));
        QVERIFY(!posted.contains(QStringLiteral("active_end_confirmed")));
    }

    // A fresh second answer after an ACTIVE conflict is a new, explicit confirmation. It travels on
    // the ordinary `/end` route with the confirmation marker, and never with the legacy disclosure
    // bit of its own.
    void activeEndCarriesOnlyTheFreshConfirmationMarker()
    {
        const QString sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");

        EndReport stop;
        stop.activeTerms = true;
        stop.hasHold = true;
        stop.hold = false;

        const QJsonObject activeBody =
            QJsonDocument::fromJson(ControlPlaneClient::buildActiveEndRequest(false, stop)).object();
        QCOMPARE(activeBody.value(QStringLiteral("active_end_confirmed")).toBool(), true);
        QCOMPARE(activeBody.value(QStringLiteral("hold")).toBool(), false);
        QVERIFY(!activeBody.contains(QStringLiteral("active_terms")));
        QVERIFY(!activeBody.contains(QStringLiteral("hold_minimum_disclosed")));

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        QJsonObject accepted;
        accepted.insert(QStringLiteral("id"), sessionId);
        accepted.insert(QStringLiteral("state"), QStringLiteral("CANCELLED"));
        fake->status = 200;
        fake->body = QJsonDocument(accepted).toJson(QJsonDocument::Compact);

        bool called = false;
        client.endSessionWithDelivery(
            sessionId, false, stop, EndDelivery::Active,
            [&](const ControlPlaneResult& result) {
                QVERIFY(result.ok);
                called = true;
            });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/%1/end").arg(sessionId));
        const QJsonObject posted = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(posted.value(QStringLiteral("active_end_confirmed")).toBool(), true);
        QVERIFY(!posted.contains(QStringLiteral("hold_minimum_disclosed")));
    }

    // The one completion rule: an unchanged non-terminal Session in a matching 200 is pending, not
    // acceptance. ENDING and every terminal state are accepted; another id or a malformed body is
    // not.
    void endAnswerAcceptsOnlyMatchingEndingOrTerminalSessions()
    {
        const QString sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");

        const auto answerFor = [&](const QString& id, const QString& state) {
            ControlPlaneResult result;
            result.ok = true;
            result.statusCode = 200;
            QJsonObject body;
            body.insert(QStringLiteral("id"), id);
            body.insert(QStringLiteral("state"), state);
            result.body = body;
            return ControlPlaneClient::classifyEndAnswer(sessionId, result);
        };

        QCOMPARE(answerFor(sessionId, QStringLiteral("READY")).kind, EndAnswerKind::Pending);
        QCOMPARE(answerFor(sessionId, QStringLiteral("ACTIVE")).kind, EndAnswerKind::Pending);
        QCOMPARE(answerFor(sessionId, QStringLiteral("ENDING")).kind, EndAnswerKind::Accepted);
        QCOMPARE(answerFor(sessionId, QStringLiteral("CANCELLED")).kind, EndAnswerKind::Accepted);
        QCOMPARE(answerFor(sessionId, QStringLiteral("COMPLETED")).kind, EndAnswerKind::Accepted);
        QCOMPARE(answerFor(QStringLiteral("other-session"), QStringLiteral("CANCELLED")).kind,
                 EndAnswerKind::Pending);

        ControlPlaneResult malformed;
        malformed.ok = true;
        malformed.statusCode = 200;
        malformed.body = QJsonObject();
        QCOMPARE(ControlPlaneClient::classifyEndAnswer(sessionId, malformed).kind,
                 EndAnswerKind::Pending);

        ControlPlaneResult conflict;
        conflict.statusCode = 409;
        conflict.ok = false;
        conflict.delivery = EndDelivery::Protected;
        QJsonObject conflictBody;
        conflictBody.insert(QStringLiteral("status_code"), 409);
        conflictBody.insert(QStringLiteral("status"), false);
        conflictBody.insert(QStringLiteral("error"), QStringLiteral("The session is active."));
        conflictBody.insert(QStringLiteral("reference"), QStringLiteral("SH-4F7KQ2"));
        conflict.body = conflictBody;
        QCOMPARE(ControlPlaneClient::classifyEndAnswer(sessionId, conflict).kind,
                 EndAnswerKind::Conflict);
    }

    // UD-04 O01: a customer's own quit - a Cancel, an End session press, or the in-stream quit
    // shortcut - is not a reported failure, whatever the attempt last recorded. A real connection
    // failure still is.
    void deliberateQuitIsNeverReportedFailed()
    {
        // The report of a quit that also carries a step a failure would have: `rig_wait` is where the
        // session was when the customer quit, not something that failed.
        EndReport quit;
        quit.customerQuit = true;
        quit.stage = QStringLiteral("connecting");
        quit.attemptStep = QStringLiteral("rig_wait");

        EndReport failure;
        failure.stage = QStringLiteral("connecting");
        failure.attemptStep = QStringLiteral("engine_connect");

        // The request-shape rule first, without a socket: a quit builds no body even when the caller
        // asks for `failed`, and a failure still builds one.
        QVERIFY2(ControlPlaneClient::buildEndRequest(true, quit).isEmpty(),
                 "a deliberate quit must never build a failed body");
        QVERIFY(ControlPlaneClient::buildEndRequest(false, quit).isEmpty());
        const QJsonObject built =
            QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(true, failure)).object();
        QCOMPARE(built.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(built.value(QStringLiteral("attempt_step")).toString(),
                 QStringLiteral("engine_connect"));
        QVERIFY2(!built.contains(QStringLiteral("customerQuit"))
                     && !built.contains(QStringLiteral("customer_quit")),
                 "the quit marker is the client's own and never travels on the wire");

        // And on the wire.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 202;
        fake->body = okBody();

        bool called = false;
        client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), true, quit,
                          [&](const ControlPlaneResult& result) {
                              QVERIFY(result.ok);
                              called = true;
                          });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{}"));

        called = false;
        client.endSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"), true, failure,
                          [&](const ControlPlaneResult& result) {
                              QVERIFY(result.ok);
                              called = true;
                          });
        QTRY_VERIFY(called);
        const QJsonObject posted = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(posted.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(posted.value(QStringLiteral("attempt_step")).toString(),
                 QStringLiteral("engine_connect"));
        // No port test was relayed for this failure, so the key is omitted (ADR-0104).
        QVERIFY(!posted.contains(QStringLiteral("port_test")));
    }

    void endBody_carriesPortTestExactlyWhenOneWasRun()
    {
        EndReport report;
        report.stage = QStringLiteral("connecting");
        report.attemptStep = QStringLiteral("engine_connect");
        report.failingPorts = QStringLiteral("TCP 48010");

        report.portTest = QJsonObject {
            { QStringLiteral("outcome"), QStringLiteral("failed") },
            { QStringLiteral("failed_mask"), 16 },
        };
        QJsonObject built =
            QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(true, report)).object();
        QCOMPARE(built.value(QStringLiteral("port_test")).toObject(), report.portTest);
        QCOMPARE(built.value(QStringLiteral("failing_ports")).toString(),
                 QStringLiteral("TCP 48010"));

        report.portTest = QJsonObject { { QStringLiteral("outcome"), QStringLiteral("clean") } };
        built = QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(true, report)).object();
        QCOMPARE(built.value(QStringLiteral("port_test")).toObject(), report.portTest);
        QVERIFY(!built.value(QStringLiteral("port_test")).toObject()
                     .contains(QStringLiteral("failed_mask")));

        // An empty object means the test was not run: the key must be absent, not `{}`.
        report.portTest = QJsonObject();
        built = QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(true, report)).object();
        QVERIFY(!built.contains(QStringLiteral("port_test")));
        QCOMPARE(built.value(QStringLiteral("failing_ports")).toString(),
                 QStringLiteral("TCP 48010"));
    }

    void sessionFetch_parsesTheSessionSchema()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody(QStringLiteral(
            "{\"authorized_through\":\"2026-09-19T01:00:00Z\",\"minutes_billed\":7}"));

        ControlPlaneResult captured;
        bool called = false;
        client.fetchSession(QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"),
                            [&](const ControlPlaneResult& result) {
                                captured = result;
                                called = true;
                            });
        QTRY_VERIFY(called);

        SessionInfo info;
        QVERIFY(SessionInfo::parse(captured.body, &info));
        QCOMPARE(info.state, QStringLiteral("ACTIVE"));
        QCOMPARE(info.minutesBilled, 7);
        QCOMPARE(info.authorizedThrough, QStringLiteral("2026-09-19T01:00:00Z"));
        QVERIFY2(!info.isTerminal(), "ACTIVE is not a terminal SessionState");

        // CUST-21/ADR-0171: `queue_place` is the customer's own one-based place while a live
        // hostless wait is open, and null outside it (`openapi.yaml:5685-5698`, minimum 1). Only a
        // JSON integer of at least 1 is a place; absent, null, a string and 0/negative all mean
        // "no place". `toInt()` on an absent key is 0, which must never be drawn as a place.
        auto parsedPlace = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            if (!value.isUndefined()) {
                body.insert(QStringLiteral("queue_place"), value);
            }
            SessionInfo parsed;
            if (!SessionInfo::parse(body, &parsed)) {
                return -1;
            }
            return parsed.queuePlace;
        };
        QCOMPARE(parsedPlace(QJsonValue(2)), 2);
        QCOMPARE(parsedPlace(QJsonValue(1)), 1);
        QCOMPARE(parsedPlace(QJsonValue(QJsonValue::Undefined)), 0);  // omitted outside a wait
        QCOMPARE(parsedPlace(QJsonValue(QJsonValue::Null)), 0);       // null outside a wait
        QCOMPARE(parsedPlace(QJsonValue(QStringLiteral("2"))), 0);    // malformed
        QCOMPARE(parsedPlace(QJsonValue(0)), 0);                      // nonpositive
        QCOMPARE(parsedPlace(QJsonValue(-3)), 0);                     // nonpositive
        // Non-integral: Qt 6.11.2's `toInt()` returns its default for a non-whole number, it does
        // not truncate (C:/Qt/Docs/Qt-6.11.2/qtcore/qjsonvalue.html:379-383). No place.
        QCOMPARE(parsedPlace(QJsonValue(2.5)), 0);

        // CUST-21/T4: `started_at` is stamped when the session is assigned (the single-OS attach
        // keeps PREPARING and sets it, `lifecycle.py:815-829`), so the client can tell an assigned
        // PREPARING from a hostless wait. A supplied date-time survives unchanged; null and absent
        // both read empty.
        auto parsedStarted = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            if (!value.isUndefined()) {
                body.insert(QStringLiteral("started_at"), value);
            }
            SessionInfo parsed;
            if (!SessionInfo::parse(body, &parsed)) {
                return QStringLiteral("<unparsed>");
            }
            return parsed.startedAt;
        };
        QCOMPARE(parsedStarted(QJsonValue(QStringLiteral("2026-11-29T00:00:00Z"))),
                 QStringLiteral("2026-11-29T00:00:00Z"));
        QVERIFY(parsedStarted(QJsonValue(QJsonValue::Null)).isEmpty());
        QVERIFY(parsedStarted(QJsonValue(QJsonValue::Undefined)).isEmpty());

        // ADR-0203 (3.59.0/3.60.0): `start_path` is how this Play reached its PC - `fast` on an
        // already-on PC, `boot` when the Play woke one, `queue` in line - and null on a historical
        // row or any session no Play started (`openapi.yaml`, StartPath). A value the closed enum
        // does not carry is read as none: the client never invents a path and never offers a seat
        // hold from a guess.
        auto parsedStartPath = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            if (!value.isUndefined()) {
                body.insert(QStringLiteral("start_path"), value);
            }
            SessionInfo parsed;
            if (!SessionInfo::parse(body, &parsed)) {
                return QStringLiteral("<unparsed>");
            }
            return parsed.startPath;
        };
        QCOMPARE(parsedStartPath(QJsonValue(QStringLiteral("fast"))), QStringLiteral("fast"));
        QCOMPARE(parsedStartPath(QJsonValue(QStringLiteral("boot"))), QStringLiteral("boot"));
        QCOMPARE(parsedStartPath(QJsonValue(QStringLiteral("queue"))), QStringLiteral("queue"));
        QVERIFY(parsedStartPath(QJsonValue(QJsonValue::Null)).isEmpty());
        QVERIFY(parsedStartPath(QJsonValue(QJsonValue::Undefined)).isEmpty());
        QVERIFY(parsedStartPath(QJsonValue(QStringLiteral("reset"))).isEmpty());

        // ADR-0203: `seat_hold` is the seat this session keeps. `minutes` is one of 10/30/60 or null
        // under `no_limit`; `billing_from` is the press for a boot and null for a queue start, which
        // bills from READY. Absent, null or a non-object means no hold.
        auto parsedSeatHold = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            if (!value.isUndefined()) {
                body.insert(QStringLiteral("seat_hold"), value);
            }
            SessionInfo parsed;
            if (!SessionInfo::parse(body, &parsed)) {
                return QStringLiteral("<unparsed>");
            }
            if (!parsed.hasSeatHold) {
                return QStringLiteral("<none>");
            }
            return QStringLiteral("%1|%2|%3")
                .arg(parsed.seatHoldMinutes)
                .arg(parsed.seatHoldNoLimit ? QStringLiteral("no_limit") : QStringLiteral("minutes"))
                .arg(parsed.seatHoldBillingFrom);
        };
        QJsonObject heldThirty;
        heldThirty.insert(QStringLiteral("minutes"), 30);
        heldThirty.insert(QStringLiteral("no_limit"), false);
        heldThirty.insert(QStringLiteral("billing_from"), QStringLiteral("2026-12-07T10:00:00Z"));
        QCOMPARE(parsedSeatHold(QJsonValue(heldThirty)),
                 QStringLiteral("30|minutes|2026-12-07T10:00:00Z"));
        QJsonObject heldNoLimit;
        heldNoLimit.insert(QStringLiteral("minutes"), QJsonValue::Null);
        heldNoLimit.insert(QStringLiteral("no_limit"), true);
        heldNoLimit.insert(QStringLiteral("billing_from"), QJsonValue::Null);
        QCOMPARE(parsedSeatHold(QJsonValue(heldNoLimit)), QStringLiteral("0|no_limit|"));
        QCOMPARE(parsedSeatHold(QJsonValue(QJsonValue::Null)), QStringLiteral("<none>"));
        QCOMPARE(parsedSeatHold(QJsonValue(QJsonValue::Undefined)), QStringLiteral("<none>"));
        QCOMPARE(parsedSeatHold(QJsonValue(QStringLiteral("30"))), QStringLiteral("<none>"));
    }

    // 3.68.0/ADR-0212 item 2: `Session.cancel_minimum_applies` is an optional nullable boolean.
    // A present JSON boolean is the server's own answer - both true and false are known values.
    void sessionCancelMinimumAppliesIsReadWhenPresent()
    {
        auto parsed = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            body.insert(QStringLiteral("cancel_minimum_applies"), value);
            SessionInfo info;
            if (!SessionInfo::parse(body, &info) || !info.hasCancelMinimumApplies) {
                return QStringLiteral("<unknown>");
            }
            return info.cancelMinimumApplies ? QStringLiteral("true") : QStringLiteral("false");
        };
        QCOMPARE(parsed(QJsonValue(true)), QStringLiteral("true"));
        QCOMPARE(parsed(QJsonValue(false)), QStringLiteral("false"));
    }

    // 3.68.0/ADR-0212 item 2: absent, null and a non-boolean value carry no server answer, so the
    // facade falls back to today's rule (a `boot` start).
    void sessionCancelMinimumAppliesAbsentOrNullIsUnknown()
    {
        auto parsed = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            if (!value.isUndefined()) {
                body.insert(QStringLiteral("cancel_minimum_applies"), value);
            }
            SessionInfo info;
            if (!SessionInfo::parse(body, &info)) {
                return QStringLiteral("<unparsed>");
            }
            return info.hasCancelMinimumApplies ? QStringLiteral("known") : QStringLiteral("unknown");
        };
        QCOMPARE(parsed(QJsonValue(QJsonValue::Undefined)), QStringLiteral("unknown"));
        QCOMPARE(parsed(QJsonValue(QJsonValue::Null)), QStringLiteral("unknown"));
        QCOMPARE(parsed(QJsonValue(QStringLiteral("true"))), QStringLiteral("unknown"));
        QCOMPARE(parsed(QJsonValue(1)), QStringLiteral("unknown"));
        QCOMPARE(parsed(QJsonValue(QJsonObject())), QStringLiteral("unknown"));
    }

    // 10-05 (D-13): `Session.two_connections` is optional; only a JSON `true` says it.
    void twoConnectionsIsTrueOnlyForTrue()
    {
        auto parsed = [](const QJsonValue& value) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("abcdef"));
            if (!value.isUndefined()) {
                body.insert(QStringLiteral("two_connections"), value);
            }
            SessionInfo info;
            return SessionInfo::parse(body, &info) && info.twoConnections;
        };
        QVERIFY(parsed(QJsonValue(true)));
        QVERIFY(!parsed(QJsonValue(false)));
        QVERIFY(!parsed(QJsonValue(QJsonValue::Undefined)));
        QVERIFY(!parsed(QJsonValue(QJsonValue::Null)));
        QVERIFY(!parsed(QJsonValue(QStringLiteral("true"))));
    }

    // 08-04 T1: a Play refused by the customer's own recent cancels is the ordinary 409 envelope
    // with the typed `PLAY_COOLDOWN` in `failure`, how long in `retry_after_seconds`, and the
    // server's own sentence in `error` (`app/errors.py:126-128`, `api/customer.py`, ADR-0203
    // AD-5/AD-6). The body below is the one `ApiError.response_body()` builds in
    // `seathub-control/tests/test_play_cooldown.py:681-695`.
    void classify_parsesThePlayCooldownRefusalAndHowLong()
    {
        const QByteArray body = QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,"
            "\"error\":\"Play reopens in 30 seconds.\","
            "\"reference\":\"SH-9K2XQ1\",\"failure\":\"PLAY_COOLDOWN\","
            "\"retry_after_seconds\":30}");
        const ControlPlaneResult refused = ControlPlaneClient::classify(409, body);
        QVERIFY(!refused.ok);
        QCOMPARE(refused.statusCode, 409);
        QCOMPARE(refused.failure, QStringLiteral("PLAY_COOLDOWN"));
        QCOMPARE(refused.retryAfterSeconds, 30);
        QCOMPARE(refused.error, QStringLiteral("Play reopens in 30 seconds."));
        QCOMPARE(refused.reference, QStringLiteral("SH-9K2XQ1"));

        // A cooldown body with no `retry_after_seconds` is still the refusal, with no length; every
        // other refusal reads 0 too, so nothing renders a count it was never sent.
        const ControlPlaneResult noLength = ControlPlaneClient::classify(
            409, QByteArrayLiteral("{\"status_code\":409,\"status\":false,"
                                   "\"error\":\"No free PC is available right now.\","
                                   "\"reference\":\"SH-1\",\"failure\":\"NO_CAPACITY\"}"));
        QCOMPARE(noLength.failure, QStringLiteral("NO_CAPACITY"));
        QCOMPARE(noLength.retryAfterSeconds, 0);
    }

    void sessionInfo_terminalStatesAreTheFourFromTheSpec()
    {
        for (const char* state : { "COMPLETED", "FAILED", "EXPIRED", "CANCELLED" }) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("x"));
            body.insert(QStringLiteral("state"), QLatin1String(state));
            SessionInfo info;
            QVERIFY(SessionInfo::parse(body, &info));
            QVERIFY2(info.isTerminal(), state);
        }

        for (const char* state : { "REQUESTED", "ALLOCATED", "PREPARING", "READY", "ACTIVE", "ENDING" }) {
            QJsonObject body;
            body.insert(QStringLiteral("id"), QStringLiteral("x"));
            body.insert(QStringLiteral("state"), QLatin1String(state));
            SessionInfo info;
            QVERIFY(SessionInfo::parse(body, &info));
            QVERIFY2(!info.isTerminal(), state);
        }
    }

    void bearerToken_isAttachedAndNeverExposed()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = okBody();

        bool called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));
    }

    // --- D-27: one trace id per Play, on every request -------------------------------------

    void traceparent_withNoTraceIdSet_addsNoHeader()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);

        QVERIFY2(!fake->lastRequest.hasRawHeader("traceparent"),
                 "no trace id was ever set, so no traceparent header is added");
    }

    void traceparent_afterSetTraceId_carriesItOnEveryRequestWithAFreshSpan()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();
        const QString traceId = QStringLiteral("0123456789abcdef0123456789abcdef");
        client.setTraceId(traceId);

        bool called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        const QByteArray first = fake->lastRequest.rawHeader("traceparent");
        QCOMPARE(first, QByteArray("00-" + traceId.toUtf8() + "-" + first.mid(36, 16) + "-01"));
        QCOMPARE(first.size(), 55); // "00-" + 32 + "-" + 16 + "-01"

        called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        const QByteArray second = fake->lastRequest.rawHeader("traceparent");
        QVERIFY2(second.startsWith(QByteArray("00-" + traceId.toUtf8() + "-")),
                 "the trace id is the same on every request of this Play");
        QVERIFY2(second != first, "the span differs between two requests");
    }

    void everyPlayCarriesAFreshRetryKey()
    {
        // ADR-0062 decision 11: every Play posts a fresh Idempotency-Key - a new uuid per press.
        // This client makes no retry of its own; a caller that presses Play twice sends two keys.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool called = false;
        client.requestSession([&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        const QByteArray first = fake->lastRequest.rawHeader("Idempotency-Key");

        called = false;
        client.requestSession([&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        const QByteArray second = fake->lastRequest.rawHeader("Idempotency-Key");

        const QRegularExpression uuidShape(
            QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"));
        QVERIFY2(uuidShape.match(QString::fromUtf8(first)).hasMatch(),
                 qPrintable(QStringLiteral("not a bare uuid: %1").arg(QString::fromUtf8(first))));
        QVERIFY2(uuidShape.match(QString::fromUtf8(second)).hasMatch(),
                 qPrintable(QStringLiteral("not a bare uuid: %1").arg(QString::fromUtf8(second))));
        QVERIFY(!QUuid::fromString(QString::fromUtf8(first)).isNull());
        QVERIFY(!QUuid::fromString(QString::fromUtf8(second)).isNull());
        QVERIFY2(first != second, "the second Play must not reuse the first Play's key");
    }

    void setTraceId_withAMalformedValue_isIgnored()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        for (const QString& malformed : {
                 QStringLiteral("0123456789ABCDEF0123456789ABCDEF"), // uppercase
                 QStringLiteral("0123456789abcdef0123456789abcde"),  // 31 chars
                 QStringLiteral(""),
                 QString(32, QLatin1Char('0')), // all zeros - W3C forbids this exact value
             }) {
            client.setTraceId(malformed);
            bool called = false;
            client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
            QTRY_VERIFY(called);
            QVERIFY2(!fake->lastRequest.hasRawHeader("traceparent"), qPrintable(malformed));
        }
    }

    void clearTraceId_stopsTheHeader()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();
        client.setTraceId(QStringLiteral("0123456789abcdef0123456789abcdef"));

        bool called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QVERIFY(fake->lastRequest.hasRawHeader("traceparent"));

        client.clearTraceId();
        called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QVERIFY2(!fake->lastRequest.hasRawHeader("traceparent"), "clearTraceId stops the header");
    }

    // WR-01 #4 (code review 06.3-REVIEW-fork.md): a malformed value used to be ignored silently,
    // which left the PREVIOUS Play's id in place - `setTraceId_withAMalformedValue_isIgnored()`
    // above never actually catches that, because it starts from no id set at all. This one sets a
    // real id first, confirms it is on the wire, then mints a malformed one (the shape
    // `beginPlayRequest()`'s own `randomTraceId()` could never actually produce, but the point is
    // the *clearing* behaviour, not how a caller would get here) and asserts the id is gone, not
    // still the old one.
    void setTraceId_withAMalformedValueAfterAValidOne_clearsItRatherThanKeepingTheOld()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        client.setTraceId(QStringLiteral("0123456789abcdef0123456789abcdef"));
        bool called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QVERIFY(fake->lastRequest.hasRawHeader("traceparent"));

        client.setTraceId(QStringLiteral("not-32-hex-chars"));
        called = false;
        client.fetchSession(QStringLiteral("s"), [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QVERIFY2(!fake->lastRequest.hasRawHeader("traceparent"),
                 "a malformed setTraceId() must clear the previous id, not keep it");
    }

    // --- liveness payload (D-34, ADR-0041) --------------------------------------------------

    void livenessPayload_carriesStateAndErrorCode()
    {
        const QByteArray body = ControlPlaneClient::buildLiveness(QStringLiteral("streaming"),
                                                                QStringLiteral("SH-4F7KQ2"));
        const QJsonObject object = QJsonDocument::fromJson(body).object();
        QCOMPARE(object.value(QStringLiteral("state")).toString(), QStringLiteral("streaming"));
        QCOMPARE(object.value(QStringLiteral("error_code")).toString(), QStringLiteral("SH-4F7KQ2"));
    }

    void livenessPayload_onlyTheThreeDocumentedStates()
    {
        QVERIFY(ControlPlaneClient::isValidLivenessState(QStringLiteral("streaming")));
        QVERIFY(!ControlPlaneClient::isValidLivenessState(QStringLiteral("reconnecting")));
        QVERIFY(ControlPlaneClient::isValidLivenessState(QStringLiteral("ending")));
        QVERIFY(!ControlPlaneClient::isValidLivenessState(QStringLiteral("ACTIVE")));
        QVERIFY(!ControlPlaneClient::isValidLivenessState(QString()));

        // A state outside the closed enum is dropped rather than sent, so the server never has
        // to reject a body this client built.
        const QByteArray body = ControlPlaneClient::buildLiveness(QStringLiteral("nonsense"),
                                                                QString());
        QVERIFY2(body.isEmpty(), "an out-of-enum state produces the pre-1.6.0 empty body");
    }

    void livenessPayload_emptyMeansThePre16Report()
    {
        QVERIFY(ControlPlaneClient::buildLiveness(QString(), QString()).isEmpty());
    }

    void errorCode_mustMatchTheAdr0008Shape()
    {
        QVERIFY(ControlPlaneClient::isValidErrorCode(QStringLiteral("SH-4F7KQ2")));
        QVERIFY(ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQ2")));

        // `SH-9K2XQ1` is `docs/spec/copy.md`'s *sample* reference, and it is well-formed -
        // which is exactly why printing it as a fallback would be worse than printing nothing:
        // it looks resolvable to support and is not (the 03-02 decision that produced
        // `SH-GENERR`). The shape check cannot tell the two apart and must not try.
        QVERIFY(ControlPlaneClient::isReferenceCode(QStringLiteral("SH-9K2XQ1")));

        // The alphabet excludes I, L, O and U so a code read off a screen is unambiguous.
        for (const char* excluded : { "SH-4F7KQI", "SH-4F7KQL", "SH-4F7KQO", "SH-4F7KQU" }) {
            QVERIFY2(!ControlPlaneClient::isReferenceCode(QLatin1String(excluded)), excluded);
        }

        // Shape violations.
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("SH-4F7KQ")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("sh-4f7kq2")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QStringLiteral("XX-4F7KQ2")));
        QVERIFY(!ControlPlaneClient::isReferenceCode(QString()));
    }

    void errorCode_aMalformedCodeIsNeverSent()
    {
        const QByteArray body = ControlPlaneClient::buildLiveness(QString(),
                                                                 QStringLiteral("not-a-code"));
        QVERIFY2(body.isEmpty(), "a malformed error_code must be dropped, not forwarded");
    }

    // --- builders ---------------------------------------------------------------------------

    void builders_matchTheDocumentedRequestBodies()
    {
        const QJsonObject login = QJsonDocument::fromJson(
            ControlPlaneClient::buildLogin(QStringLiteral("someone@example.com"),
                                           QStringLiteral("a password"))).object();
        QCOMPARE(login.value(QStringLiteral("identifier")).toString(),
                 QStringLiteral("someone@example.com"));
        QCOMPARE(login.value(QStringLiteral("password")).toString(), QStringLiteral("a password"));
        QCOMPARE(login.size(), 2);

        // A-ID: with a region named, the raw typed text goes out untouched beside the ISO code. The
        // client sends exactly what was typed (separators, trunk zero and all) and no dial code.
        const QJsonObject phone = QJsonDocument::fromJson(
            ControlPlaneClient::buildLogin(QStringLiteral("(079) 000-0000"),
                                           QStringLiteral("a password"), QStringLiteral("JO"))).object();
        QCOMPARE(phone.value(QStringLiteral("identifier")).toString(), QStringLiteral("(079) 000-0000"));
        QCOMPARE(phone.value(QStringLiteral("region")).toString(), QStringLiteral("JO"));
        QCOMPARE(phone.size(), 3);
        QVERIFY(!phone.contains(QStringLiteral("phone_e164")));
    }

    // A-68 / D-06 reversal, contract 3.3.0 (ADR-0064): `SessionCreateRequest` carries no quality
    // field at all - the customer's saved Settings are the only decider of stream quality.
    void sessionCreateBodyIsEmpty()
    {
        QCOMPARE(ControlPlaneClient::buildSessionCreate(), QByteArrayLiteral("{}"));
    }

    // ADR-0074 X02 (contract 3.11.0): the one optional field a Play request may now carry is the
    // SHA-256 of the client certificate, in the contract's own shape (`^[0-9a-f]{64}$`). A value
    // that does not match is never sent - the server would ignore it - and there is still no
    // quality field.
    void sessionCreateNamesTheClientCertificateOnlyWhenItIsWellFormed()
    {
        const QString good = QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        const QJsonObject body =
            QJsonDocument::fromJson(ControlPlaneClient::buildSessionCreate(good)).object();
        QCOMPARE(body.size(), 1);
        QCOMPARE(body.value(QStringLiteral("client_cert_sha256")).toString(), good);

        const QStringList notSent = {
            QString(),
            good.toUpper(),
            good.left(63),
            good + QLatin1Char('0'),
            good.left(63) + QLatin1Char('g'),
            good + QLatin1Char('\n'),
            QStringLiteral(" ") + good.left(63),
        };
        for (const QString& value : notSent) {
            QVERIFY2(!ControlPlaneClient::isClientCertSha256(value), qPrintable(value));
            QCOMPARE(ControlPlaneClient::buildSessionCreate(value), QByteArrayLiteral("{}"));
        }
        QVERIFY(ControlPlaneClient::isClientCertSha256(good));
    }

    void thePlayRequestCarriesTheClientCertificateAndStillAFreshRetryKey()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();
        const QString good = QStringLiteral("abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");

        bool called = false;
        client.requestSession(good, [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions"));
        const QJsonObject sent = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(sent.value(QStringLiteral("client_cert_sha256")).toString(), good);
        QVERIFY2(!sent.contains(QStringLiteral("quality_profile")), "a Play request carries no quality");
        QVERIFY(!fake->lastRequest.rawHeader("Idempotency-Key").isEmpty());

        // The overload with no certificate is the pre-3.11.0 body, unchanged.
        called = false;
        client.requestSession([&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastBody, QByteArrayLiteral("{}"));
    }

    // ADR-0074 W03: `warm_return` is an optional boolean that defaults to false. Only the JSON
    // literal `true` turns it on, so a server that does not know the field, or sends something else,
    // never makes this client skip a PIN.
    void authorizationWarmReturnIsTrueOnlyForTheBooleanTrue()
    {
        const auto parseWith = [](const QJsonValue& value, bool present) {
            QJsonObject body;
            body.insert(QStringLiteral("session_id"), QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111"));
            if (present) {
                body.insert(QStringLiteral("warm_return"), value);
            }
            SessionAuthorization auth;
            const bool parsed = SessionAuthorization::parse(body, &auth);
            return parsed && auth.warmReturn;
        };

        QVERIFY(parseWith(QJsonValue(true), true));
        QVERIFY2(!parseWith(QJsonValue(), false), "absent means false");
        QVERIFY2(!parseWith(QJsonValue(QJsonValue::Null), true), "null means false");
        QVERIFY(!parseWith(QJsonValue(false), true));
        QVERIFY2(!parseWith(QJsonValue(QStringLiteral("true")), true), "a string is not the boolean true");
        QVERIFY2(!parseWith(QJsonValue(1), true), "a number is not the boolean true");
    }

    // ADR-0074 W04 (contract 3.11.0), the customer app's half: the delivered-time report goes to the
    // route of the session it names, with the customer token, and its body is exactly the three
    // fields of `StreamTimeReport`. The server binds it to the caller's own session (another
    // customer's answers 404); the client's part is that it can name no other route.
    void streamReportIsSessionBound()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral("{\"session_id\":\"aaaabbbb-cccc-dddd-eeee-ffff00001111\",\"delivered_ms\":61234}");

        const QString sessionA = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");
        const QString sessionB = QStringLiteral("bbbbcccc-dddd-eeee-ffff-000011112222");

        ControlPlaneResult received;
        bool called = false;
        client.postStreamTime(sessionA, 2, 61234, false, [&](const ControlPlaneResult& result) {
            received = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QVERIFY(received.ok);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/aaaabbbb-cccc-dddd-eeee-ffff00001111/stream-time"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));
        const QJsonObject sent = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(sent.size(), 3);
        QCOMPARE(sent.value(QStringLiteral("segment_no")).toInt(), 2);
        QCOMPARE(sent.value(QStringLiteral("delivered_ms")).toInteger(), qint64(61234));
        QVERIFY(sent.value(QStringLiteral("closed")).isBool());
        QCOMPARE(sent.value(QStringLiteral("closed")).toBool(), false);

        // A second session is a second route; nothing carries over from the first call.
        called = false;
        client.postStreamTime(sessionB, 1, 5000, true, [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/bbbbcccc-dddd-eeee-ffff-000011112222/stream-time"));
        const QJsonObject second = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(second.value(QStringLiteral("segment_no")).toInt(), 1);
        QCOMPARE(second.value(QStringLiteral("closed")).toBool(), true);

        // An id that tries to add structure stays one path segment under the same route.
        called = false;
        client.postStreamTime(QStringLiteral("aa/../../admin"), 1, 1, false,
                              [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/aa%2F..%2F..%2Fadmin/stream-time"));

        // A refusal is the server's answer to this exact report and is handed back untouched.
        fake->status = 404;
        fake->body = refusedBody(QStringLiteral("No such session."), QStringLiteral("SH-3K2XQ1"));
        called = false;
        client.postStreamTime(sessionA, 1, 1, false, [&](const ControlPlaneResult& result) {
            received = result;
            called = true;
        });
        QTRY_VERIFY(called);
        QVERIFY(!received.ok);
        QCOMPARE(received.statusCode, 404);
    }

    // The contract's bounds (`StreamTimeReport`: segment_no >= 1, delivered_ms >= 0, a 32-bit
    // integer): the body builder holds every value inside them instead of sending a 422.
    void streamReportBodyStaysInsideTheContractsBounds()
    {
        const auto parse = [](int segment, qint64 ms, bool closed) {
            return QJsonDocument::fromJson(ControlPlaneClient::buildStreamTimeReport(segment, ms, closed)).object();
        };
        QCOMPARE(parse(0, 10, false).value(QStringLiteral("segment_no")).toInt(), 1);
        QCOMPARE(parse(-4, 10, false).value(QStringLiteral("segment_no")).toInt(), 1);
        QCOMPARE(parse(1, -5, false).value(QStringLiteral("delivered_ms")).toInteger(), qint64(0));
        QCOMPARE(parse(1, qint64(1) << 40, true).value(QStringLiteral("delivered_ms")).toInteger(),
                 qint64(2147483647));
        QCOMPARE(parse(3, 0, true).value(QStringLiteral("delivered_ms")).toInteger(), qint64(0));
    }

    // ADR-0074 HI06: the existing liveness beat is the checkpoint cadence. The observer runs once
    // before each full liveness report leaves, and not for anything else; clearing it stops it.
    void theLivenessBeatObserverRunsBeforeEachLivenessReportAndNothingElse()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        int observed = 0;
        QVector<int> requestsSeenByObserver;
        client.setLivenessBeatObserver([&]() {
            ++observed;
            requestsSeenByObserver.append(fake->paths.size());
        });

        int answered = 0;
        const ControlPlaneClient::Callback done = [&](const ControlPlaneResult&) { ++answered; };
        const QString session = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");
        client.postLiveness(session, QJsonObject(), done);
        client.postLiveness(session, QJsonObject(), done);
        client.fetchWallet(done);
        client.fetchSession(session, done);
        QTRY_COMPARE(answered, 4);

        QCOMPARE(observed, 2);
        // Before each report left, not after: the first saw no request yet, the second one.
        QCOMPARE(requestsSeenByObserver, (QVector<int>{ 0, 1 }));

        client.setLivenessBeatObserver({});
        client.postLiveness(session, QJsonObject(), done);
        QTRY_COMPARE(answered, 5);
        QCOMPARE(observed, 2);
    }

    // --- Phase 5 plan 02: the launch, balance, sign-out and password routes ------------------

    void fetchMe_getsTheDocumentedRouteWithTheCredentialAndParsesTheAccount()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral(
            "{\"id\":\"6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e\",\"display_name\":\"Lina\","
            "\"username\":\"lina\",\"email\":\"lina@example.com\",\"phone_e164\":\"+962790000000\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}");

        ControlPlaneResult captured;
        bool called = false;
        client.fetchMe([&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/me"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        QVERIFY(captured.ok);
        AccountInfo account;
        QVERIFY(AccountInfo::parse(captured.body, &account));
        QCOMPARE(account.id, QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
        QCOMPARE(account.displayName, QStringLiteral("Lina"));
        QCOMPARE(account.username, QStringLiteral("lina"));
        QCOMPARE(account.email, QStringLiteral("lina@example.com"));
        QCOMPARE(account.phoneE164, QStringLiteral("+962790000000"));
        QVERIFY(account.emailVerified);
    }

    void accountParse_needsOnlyAnId()
    {
        // A phone-only account has no username and no email; that is a normal account.
        QJsonObject minimal;
        minimal.insert(QStringLiteral("id"), QStringLiteral("abc"));
        AccountInfo account;
        QVERIFY(AccountInfo::parse(minimal, &account));
        QCOMPARE(account.id, QStringLiteral("abc"));
        QVERIFY(account.email.isEmpty());
        QVERIFY(account.username.isEmpty());
        QVERIFY(!account.emailVerified);

        // Null members (the schema's nullable username/email/phone) read as empty, not as text.
        QJsonObject nulls = minimal;
        nulls.insert(QStringLiteral("username"), QJsonValue::Null);
        nulls.insert(QStringLiteral("email"), QJsonValue::Null);
        QVERIFY(AccountInfo::parse(nulls, &account));
        QVERIFY(account.username.isEmpty());

        // Without an id there is no account.
        QVERIFY(!AccountInfo::parse(QJsonObject(), &account));
        QJsonObject emptyId;
        emptyId.insert(QStringLiteral("id"), QString());
        QVERIFY(!AccountInfo::parse(emptyId, &account));
    }

    void theAccountReadCarriesTheAccessStatus()
    {
        // Phase 6 Task 10: empty means the server sent none. The same object is parsed into again,
        // so a field the next answer leaves out does not survive from the one before.
        QJsonObject body;
        body.insert(QStringLiteral("id"), QStringLiteral("abc"));
        AccountInfo account;

        body.insert(QStringLiteral("access_status"), QStringLiteral("pending"));
        QVERIFY(AccountInfo::parse(body, &account));
        QCOMPARE(account.accessStatus, QStringLiteral("pending"));

        body.insert(QStringLiteral("access_status"), QStringLiteral("approved"));
        QVERIFY(AccountInfo::parse(body, &account));
        QCOMPARE(account.accessStatus, QStringLiteral("approved"));

        body.remove(QStringLiteral("access_status"));
        QVERIFY(AccountInfo::parse(body, &account));
        QCOMPARE(account.accessStatus, QString());
    }

    void fetchContact_getsTheDocumentedRouteWithTheCredential()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral("{\"whatsapp_url\":\"https://wa.me/962789688634\"}");

        bool called = false;
        client.fetchContact([&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/me/contact"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));
    }

    void fetchMe_withoutACredential_attachesNoAuthorizationHeader()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 401;
        fake->body = refusedBody(QStringLiteral("Please sign in again."), QStringLiteral("SH-3K2XQ1"));

        ControlPlaneResult captured;
        bool called = false;
        client.fetchMe([&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QVERIFY2(fake->lastRequest.rawHeader("Authorization").isEmpty(),
                 "no credential means no Authorization header, never an empty Bearer");
        QVERIFY(!captured.ok);
        QCOMPARE(captured.statusCode, 401);
        QCOMPARE(captured.toFailure().kind, FailureKind::Auth);
    }

    void fetchWallet_getsTheDocumentedRouteWithTheCredentialAndParsesTheBalance()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral(
            "{\"balance_minutes\":135,\"updated_at\":\"2026-09-21T10:00:00Z\"}");

        ControlPlaneResult captured;
        bool called = false;
        client.fetchWallet([&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/wallet"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        QVERIFY(captured.ok);
        WalletInfo wallet;
        QVERIFY(WalletInfo::parse(captured.body, &wallet));
        QCOMPARE(wallet.balanceMinutes, qint64(135));
        QCOMPARE(wallet.updatedAt, QStringLiteral("2026-09-21T10:00:00Z"));
    }

    void walletParse_neverInventsABalance()
    {
        WalletInfo wallet;

        // Zero is a real balance and parses as zero...
        QJsonObject zero;
        zero.insert(QStringLiteral("balance_minutes"), 0);
        QVERIFY(WalletInfo::parse(zero, &wallet));
        QCOMPARE(wallet.balanceMinutes, qint64(0));

        // ...but a body that has no balance is not zero, and neither is one that is not a number.
        QVERIFY(!WalletInfo::parse(QJsonObject(), &wallet));
        QJsonObject text;
        text.insert(QStringLiteral("balance_minutes"), QStringLiteral("135"));
        QVERIFY(!WalletInfo::parse(text, &wallet));
        QJsonObject nul;
        nul.insert(QStringLiteral("balance_minutes"), QJsonValue::Null);
        QVERIFY(!WalletInfo::parse(nul, &wallet));
        // ADR-0075: a valid delayed debit can leave the balance below zero, and that is a real
        // balance to display, not a broken body.
        QJsonObject negative;
        negative.insert(QStringLiteral("balance_minutes"), -5);
        QVERIFY(WalletInfo::parse(negative, &wallet));
        QCOMPARE(wallet.balanceMinutes, qint64(-5));
        negative.insert(QStringLiteral("balance_minutes"), -3);
        QVERIFY(WalletInfo::parse(negative, &wallet));
        QCOMPARE(wallet.balanceMinutes, qint64(-3));
    }

    void logout_postsWithTheCredentialAndA204IsSuccess()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 204;
        fake->body = QByteArray();

        ControlPlaneResult captured;
        bool called = false;
        client.logout([&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/auth/logout"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));
        QVERIFY2(captured.ok, "204 No Content is the documented success for logout");
        QCOMPARE(captured.statusCode, 204);
    }

    void logout_aRefusalOrAnUnreachableServerIsAFailureTheCallerCanIgnore()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));

        for (int status : { 401, 500, 0 }) {
            fake->status = status;
            fake->body = QByteArray();
            ControlPlaneResult captured;
            bool called = false;
            client.logout([&](const ControlPlaneResult& result) {
                captured = result;
                called = true;
            });
            QTRY_VERIFY(called);
            QVERIFY2(!captured.ok, qPrintable(QString::number(status)));
            QCOMPARE(captured.statusCode, status);
        }
    }

    void classify_only204MayCarryNoBody()
    {
        QVERIFY(ControlPlaneClient::classify(204, QByteArray()).ok);
        // The HR-02 rule stands for every other 2xx: no body is no evidence of success.
        QVERIFY(!ControlPlaneClient::classify(200, QByteArray()).ok);
        QVERIFY(!ControlPlaneClient::classify(202, QByteArray()).ok);
    }

    void login_postsUnauthenticatedAndParsesABodyWithOnlyAnAccessToken()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        // A credential is present on the client - login must not send it (it is how you get one).
        client.setAccessToken(QStringLiteral("a-stale-credential"));
        fake->status = 200;
        fake->body = QByteArrayLiteral("{\"access_token\":\"sb_at_permanent\"}");

        ControlPlaneResult captured;
        bool called = false;
        client.login(QStringLiteral("lina@example.com"), QStringLiteral("hunter2"),
                     [&](const ControlPlaneResult& result) {
                         captured = result;
                         called = true;
                     });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/auth/login"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("POST"));
        QVERIFY2(fake->lastRequest.rawHeader("Authorization").isEmpty(),
                 "login is unauthenticated: no credential may be attached");

        QVERIFY(captured.ok);
        AuthTokenPair pair;
        QVERIFY2(AuthTokenPair::parse(captured.body, &pair),
                 "ADR-0050: the body carries one access token and nothing else");
        QCOMPARE(pair.accessToken, QStringLiteral("sb_at_permanent"));
        QVERIFY(pair.refreshToken.isEmpty());
    }

    void login_postsTheRawTextAndTheRegionAndNothingElse()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = QByteArrayLiteral("{\"access_token\":\"sb_at_permanent\"}");

        bool called = false;
        client.login(QStringLiteral("0790000000"), QStringLiteral("hunter2"), QStringLiteral("JO"),
                     [&](const ControlPlaneResult&) { called = true; });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/auth/login"));
        const QJsonObject sent = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(sent.value(QStringLiteral("identifier")).toString(), QStringLiteral("0790000000"));
        QCOMPARE(sent.value(QStringLiteral("password")).toString(), QStringLiteral("hunter2"));
        QCOMPARE(sent.value(QStringLiteral("region")).toString(), QStringLiteral("JO"));
        QCOMPARE(sent.size(), 3);
    }

    void requestSession_aNamedKeyIsSentAsItIsAndAnEmptyOneIsMinted()
    {
        // A-LC: the repeat of a Play that answered `PREVIOUS_SESSION_ENDING` sends the SAME
        // Idempotency-Key; a call that names none gets a fresh one each time.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral("{\"id\":\"s1\"}");

        int completed = 0;
        const ControlPlaneClient::Callback done = [&](const ControlPlaneResult&) { ++completed; };
        const QString key = QStringLiteral("11111111-2222-3333-4444-555555555555");

        client.requestSession(QString(), key, done);
        QTRY_COMPARE(completed, 1);
        QCOMPARE(fake->lastRequest.rawHeader("Idempotency-Key"), key.toUtf8());

        client.requestSession(QString(), key, done);
        QTRY_COMPARE(completed, 2);
        QCOMPARE(fake->lastRequest.rawHeader("Idempotency-Key"), key.toUtf8());

        client.requestSession(QString(), QString(), done);
        QTRY_COMPARE(completed, 3);
        const QByteArray minted = fake->lastRequest.rawHeader("Idempotency-Key");
        QVERIFY(!minted.isEmpty());
        QVERIFY(minted != key.toUtf8());
        QVERIFY2(!QUuid(QString::fromLatin1(minted)).isNull(), "a minted key is a uuid");

        client.requestSession(done);
        QTRY_COMPARE(completed, 4);
        QVERIFY(fake->lastRequest.rawHeader("Idempotency-Key") != minted);
    }

    void login_aRefusalKeepsTheServersOwnSentence()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 401;
        fake->body = refusedBody(QStringLiteral("That password isn't right."),
                                 QStringLiteral("SH-4F7KQ2"));

        ControlPlaneResult captured;
        bool called = false;
        client.login(QStringLiteral("lina@example.com"), QStringLiteral("wrong"),
                     [&](const ControlPlaneResult& result) {
                         captured = result;
                         called = true;
                     });
        QTRY_VERIFY(called);

        QVERIFY(!captured.ok);
        QCOMPARE(captured.error, QStringLiteral("That password isn't right."));
        QCOMPARE(captured.reference, QStringLiteral("SH-4F7KQ2"));
    }

    void theRetiredRefreshRouteIsNeverBuilt()
    {
        // ADR-0050 made sessions permanent: there is no refresh token and no refresh request. The
        // route is gone from the client, and this proves it two ways - the sources do not name it,
        // and no public call the client makes ever reaches it.
        QDir dir(QCoreApplication::applicationDirPath());
        QString sourceDir;
        for (int depth = 0; depth < 8 && sourceDir.isEmpty(); ++depth) {
            const QString candidate = dir.filePath(QStringLiteral("app/seathub"));
            if (QFile::exists(candidate + QStringLiteral("/control_plane_client.h"))) {
                sourceDir = candidate;
            }
            else if (!dir.cdUp()) {
                break;
            }
        }
        QVERIFY2(!sourceDir.isEmpty(), "app/seathub could not be located from the test binary");
        for (const QString& name : { QStringLiteral("control_plane_client.h"),
                                     QStringLiteral("control_plane_client.cpp") }) {
            QFile file(sourceDir + QLatin1Char('/') + name);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));
            const QString text = QString::fromUtf8(file.readAll());
            QVERIFY2(!text.contains(QStringLiteral("auth/refresh")),
                     qPrintable(name + QStringLiteral(" still names the refresh route")));
            QVERIFY2(!text.contains(QStringLiteral("buildRefreshRequest")),
                     qPrintable(name + QStringLiteral(" still has the refresh request builder")));
        }

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = okBody();

        int completed = 0;
        const ControlPlaneClient::Callback done = [&](const ControlPlaneResult&) { ++completed; };
        client.login(QStringLiteral("a@b.co"), QStringLiteral("pw"), done);
        client.logout(done);
        client.fetchMe(done);
        client.fetchWallet(done);
        client.requestSession(done);
        client.fetchSession(QStringLiteral("s"), done);
        client.fetchSessionAuthorization(QStringLiteral("s"), done);
        client.postLiveness(QStringLiteral("s"), QStringLiteral("streaming"), QString(), done);
        client.endSession(QStringLiteral("s"), false, done);
        client.fetchSessionList(QString(), 15, done);
        client.fetchWalletHistory(QString(), 15, done);
        client.fetchTopupNotices(QString(), 15, done);
        client.fetchUsage(done);
        QTRY_COMPARE(completed, 13);

        for (const QString& path : fake->paths) {
            QVERIFY2(!path.contains(QStringLiteral("refresh")),
                     qPrintable(QStringLiteral("a request was built for %1").arg(path)));
        }
    }

    void tokenPair_parsesTheSignInResponse()
    {
        QJsonObject body;
        body.insert(QStringLiteral("access_token"), QStringLiteral("a"));
        body.insert(QStringLiteral("refresh_token"), QStringLiteral("r"));
        body.insert(QStringLiteral("access_expires_at"), QStringLiteral("2026-09-19T01:00:00Z"));
        body.insert(QStringLiteral("refresh_expires_at"), QStringLiteral("2026-10-19T01:00:00Z"));

        AuthTokenPair pair;
        QVERIFY(AuthTokenPair::parse(body, &pair));
        QCOMPARE(pair.accessToken, QStringLiteral("a"));
        QCOMPARE(pair.refreshToken, QStringLiteral("r"));
        QVERIFY(pair.accessExpiresAt.startsWith(QStringLiteral("2026-09-19")));
    }

    // --- Phase 5 plan 09: the profile's three lists and its totals ----------------------------------

    void listPath_data()
    {
        QTest::addColumn<QString>("cursor");
        QTest::addColumn<QString>("expected");

        QTest::newRow("first page") << QString()
                                    << QStringLiteral("/api/sessions?limit=15");
        QTest::newRow("a plain cursor") << QStringLiteral("abc123")
                                        << QStringLiteral("/api/sessions?limit=15&cursor=abc123");
        // The cursor is the server's and opaque: whatever it holds, nothing in it can add structure to
        // the query, and nothing else is done to it.
        QTest::newRow("base64 characters")
            << QStringLiteral("ab+/=cd")
            << QStringLiteral("/api/sessions?limit=15&cursor=ab%2B%2F%3Dcd");
        QTest::newRow("a cursor that tries to add a parameter")
            << QStringLiteral("x&limit=100")
            << QStringLiteral("/api/sessions?limit=15&cursor=x%26limit%3D100");
        QTest::newRow("a cursor that tries to end the query")
            << QStringLiteral("x#y") << QStringLiteral("/api/sessions?limit=15&cursor=x%23y");
    }

    void listPath()
    {
        QFETCH(QString, cursor);
        QFETCH(QString, expected);

        QCOMPARE(ControlPlaneClient::listPath(QStringLiteral("/api/sessions"), 15, cursor), expected);
    }

    void listRoutes_data()
    {
        QTest::addColumn<int>("which");
        QTest::addColumn<QString>("path");

        QTest::newRow("sessions") << 0 << QStringLiteral("/api/sessions");
        QTest::newRow("credit history") << 1 << QStringLiteral("/api/wallet/history");
        QTest::newRow("top-up notices") << 2 << QStringLiteral("/api/topup-notices");
    }

    void listRoutes()
    {
        QFETCH(int, which);
        QFETCH(QString, path);

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral("{}");

        int completed = 0;
        const ControlPlaneClient::Callback done = [&](const ControlPlaneResult&) { ++completed; };
        auto ask = [&](const QString& cursor) {
            switch (which) {
            case 0:
                client.fetchSessionList(cursor, 15, done);
                break;
            case 1:
                client.fetchWalletHistory(cursor, 15, done);
                break;
            default:
                client.fetchTopupNotices(cursor, 15, done);
                break;
            }
        };

        // The first page: the documented route, a page of fifteen and no cursor at all.
        ask(QString());
        QTRY_COMPARE(completed, 1);
        QCOMPARE(fake->lastPath, path);
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(fake->lastQuery, QStringLiteral("limit=15"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        // The next page: the server's cursor, sent back as it came.
        ask(QStringLiteral("opaque+cursor/=="));
        QTRY_COMPARE(completed, 2);
        QCOMPARE(fake->lastPath, path);
        QCOMPARE(fake->lastQuery, QStringLiteral("limit=15&cursor=opaque%2Bcursor%2F%3D%3D"));
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));
    }

    void usageRoute_getsTheDocumentedRouteWithTheCredentialAndNothingElse()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral("{\"minutes_played\":135,\"balance_minutes\":45}");

        ControlPlaneResult captured;
        bool called = false;
        client.fetchUsage([&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QCOMPARE(fake->lastPath, QStringLiteral("/api/usage"));
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        QVERIFY(fake->lastQuery.isEmpty());
        QCOMPARE(fake->lastRequest.rawHeader("Authorization"),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        UsageInfo usage;
        QVERIFY(captured.ok);
        QVERIFY(UsageInfo::parse(captured.body, &usage));
        QCOMPARE(usage.minutesPlayed, qint64(135));
        QCOMPARE(usage.balanceMinutes, qint64(45));
    }

    void aListReadWithoutACredentialIsRefusedAndAttachesNoHeader()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 401;
        fake->body = QByteArrayLiteral("{\"error\":\"Please sign in.\",\"reference\":\"SH-3K2XQ1\"}");

        ControlPlaneResult captured;
        bool called = false;
        client.fetchSessionList(QString(), 15, [&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_VERIFY(called);

        QVERIFY(fake->lastRequest.rawHeader("Authorization").isEmpty());
        QVERIFY(!captured.ok);
        QCOMPARE(captured.statusCode, 401);
        QCOMPARE(captured.toFailure().kind, FailureKind::Auth);
    }

    void sessionPage_parsesTheRowsAndTheCursorAndDrawsNothingAboutARig()
    {
        // The wire may carry members this client does not draw. Even a rig's name and id, which the
        // contract's session row does not have, are not read into anything.
        const QByteArray text = QByteArrayLiteral(
            "{\"sessions\":["
            "{\"id\":\"a\",\"state\":\"COMPLETED\",\"minutes_billed\":135,"
            "\"requested_at\":\"2026-09-12T18:40:00Z\",\"started_at\":\"2026-09-12T18:41:00Z\","
            "\"ended_at\":\"2026-09-12T20:56:00Z\",\"end_reason\":\"CUSTOMER_ENDED\","
            "\"host_id\":\"rig-7\",\"host_name\":\"Rig 07\"},"
            "{\"id\":\"b\",\"state\":\"EXPIRED\",\"minutes_billed\":0,"
            "\"requested_at\":\"2026-09-11T10:00:00Z\",\"started_at\":null,\"ended_at\":null,"
            "\"end_reason\":null}"
            "],\"next_cursor\":\"opaque-1\"}");
        const QJsonObject body = QJsonDocument::fromJson(text).object();

        CustomerSessionPage page;
        QVERIFY(CustomerSessionPage::parse(body, &page));
        QCOMPARE(page.rows.size(), 2);
        QCOMPARE(page.nextCursor, QStringLiteral("opaque-1"));

        QCOMPARE(page.rows.at(0).id, QStringLiteral("a"));
        QCOMPARE(page.rows.at(0).state, QStringLiteral("COMPLETED"));
        QCOMPARE(page.rows.at(0).minutesBilled, 135);
        QCOMPARE(page.rows.at(0).requestedAt, QStringLiteral("2026-09-12T18:40:00Z"));
        QCOMPARE(page.rows.at(0).endReason, QStringLiteral("CUSTOMER_ENDED"));

        // A null end reason is no reason, not the word "null".
        QCOMPARE(page.rows.at(1).endReason, QString());
        QCOMPARE(page.rows.at(1).minutesBilled, 0);

        // The last page has a null cursor, and that is the empty string.
        QJsonObject last = body;
        last.insert(QStringLiteral("next_cursor"), QJsonValue::Null);
        QVERIFY(CustomerSessionPage::parse(last, &page));
        QVERIFY(page.nextCursor.isEmpty());

        // An empty page is a page.
        QJsonObject empty;
        empty.insert(QStringLiteral("sessions"), QJsonArray());
        empty.insert(QStringLiteral("next_cursor"), QJsonValue::Null);
        QVERIFY(CustomerSessionPage::parse(empty, &page));
        QVERIFY(page.rows.isEmpty());
    }

    void ledgerPage_parsesTheSignedMinutesAsTheServerSentThem()
    {
        const QByteArray text = QByteArrayLiteral(
            "{\"entries\":["
            "{\"id\":\"l1\",\"kind\":\"topup_credit\",\"amount_minutes\":300,\"session_id\":null,"
            "\"minute_index\":null,\"created_at\":\"2026-09-12T18:40:00Z\"},"
            "{\"id\":\"l2\",\"kind\":\"session_debit\",\"amount_minutes\":-1,"
            "\"session_id\":\"a\",\"minute_index\":4,\"created_at\":\"2026-09-12T18:45:00Z\"}"
            "],\"next_cursor\":null}");

        LedgerPage page;
        QVERIFY(LedgerPage::parse(QJsonDocument::fromJson(text).object(), &page));
        QCOMPARE(page.rows.size(), 2);
        QCOMPARE(page.rows.at(0).kind, QStringLiteral("topup_credit"));
        QCOMPARE(page.rows.at(0).amountMinutes, qint64(300));
        QCOMPARE(page.rows.at(1).kind, QStringLiteral("session_debit"));
        QCOMPARE(page.rows.at(1).amountMinutes, qint64(-1));
        QVERIFY(page.nextCursor.isEmpty());
    }

    void noticePage_anOpenNoticeHasNoMinutesAndAClosedOneHasTheOperatorsOwn()
    {
        const QByteArray text = QByteArrayLiteral(
            "{\"notices\":["
            "{\"id\":\"n1\",\"sent_at\":\"2026-09-13T09:00:00Z\",\"credited_at\":null,"
            "\"credited_minutes\":null},"
            "{\"id\":\"n2\",\"sent_at\":\"2026-09-10T09:00:00Z\","
            "\"credited_at\":\"2026-09-10T09:30:00Z\",\"credited_minutes\":300}"
            "],\"next_cursor\":\"opaque-2\"}");

        TopupNoticePage page;
        QVERIFY(TopupNoticePage::parse(QJsonDocument::fromJson(text).object(), &page));
        QCOMPARE(page.rows.size(), 2);
        QCOMPARE(page.nextCursor, QStringLiteral("opaque-2"));

        QCOMPARE(page.rows.at(0).creditedAt, QString());
        QCOMPARE(page.rows.at(0).creditedMinutes, qint64(-1));
        QCOMPARE(page.rows.at(1).creditedAt, QStringLiteral("2026-09-10T09:30:00Z"));
        QCOMPARE(page.rows.at(1).creditedMinutes, qint64(300));
    }

    void aPageThatIsNotAPageIsNotAnEmptyOne()
    {
        // A body with no array where the list belongs, and a row with no id, are contract violations:
        // reading either as "nothing to show" would tell a customer their history is empty.
        CustomerSessionPage sessions;
        LedgerPage ledger;
        TopupNoticePage notices;

        QVERIFY(!CustomerSessionPage::parse(QJsonObject(), &sessions));
        QVERIFY(!LedgerPage::parse(QJsonObject(), &ledger));
        QVERIFY(!TopupNoticePage::parse(QJsonObject(), &notices));

        QJsonObject notAnArray;
        notAnArray.insert(QStringLiteral("sessions"), QStringLiteral("none"));
        QVERIFY(!CustomerSessionPage::parse(notAnArray, &sessions));

        QJsonObject rowWithoutAnId;
        QJsonArray rows;
        QJsonObject row;
        row.insert(QStringLiteral("minutes_billed"), 5);
        rows.append(row);
        rowWithoutAnId.insert(QStringLiteral("sessions"), rows);
        QVERIFY(!CustomerSessionPage::parse(rowWithoutAnId, &sessions));

        // A ledger row whose amount is not a number is not an amount of zero.
        QJsonObject ledgerRow;
        ledgerRow.insert(QStringLiteral("id"), QStringLiteral("l"));
        ledgerRow.insert(QStringLiteral("kind"), QStringLiteral("refund"));
        ledgerRow.insert(QStringLiteral("amount_minutes"), QStringLiteral("30"));
        QJsonArray ledgerRows;
        ledgerRows.append(ledgerRow);
        QJsonObject ledgerBody;
        ledgerBody.insert(QStringLiteral("entries"), ledgerRows);
        QVERIFY(!LedgerPage::parse(ledgerBody, &ledger));
    }

    void usageParse_neverInventsATotal()
    {
        UsageInfo usage;

        // Zero played and zero left are real answers.
        QJsonObject zero;
        zero.insert(QStringLiteral("minutes_played"), 0);
        zero.insert(QStringLiteral("balance_minutes"), 0);
        QVERIFY(UsageInfo::parse(zero, &usage));
        QCOMPARE(usage.minutesPlayed, qint64(0));
        QCOMPARE(usage.balanceMinutes, qint64(0));

        // A negative balance is a real, signed balance (ADR-0075); the played total is a count.
        QJsonObject signedBalance;
        signedBalance.insert(QStringLiteral("minutes_played"), 11);
        signedBalance.insert(QStringLiteral("balance_minutes"), -3);
        QVERIFY(UsageInfo::parse(signedBalance, &usage));
        QCOMPARE(usage.minutesPlayed, qint64(11));
        QCOMPARE(usage.balanceMinutes, qint64(-3));

        // A body missing either total, carrying text, or with a negative played total is not a total.
        QVERIFY(!UsageInfo::parse(QJsonObject(), &usage));
        QJsonObject onlyOne;
        onlyOne.insert(QStringLiteral("minutes_played"), 30);
        QVERIFY(!UsageInfo::parse(onlyOne, &usage));
        QJsonObject text;
        text.insert(QStringLiteral("minutes_played"), QStringLiteral("30"));
        text.insert(QStringLiteral("balance_minutes"), 10);
        QVERIFY(!UsageInfo::parse(text, &usage));
        QJsonObject negative;
        negative.insert(QStringLiteral("minutes_played"), -3);
        negative.insert(QStringLiteral("balance_minutes"), 10);
        QVERIFY(!UsageInfo::parse(negative, &usage));
    }

    void baseUrl_isTheSameHostTheReleaseFeedUses()
    {
        QCOMPARE(ControlPlaneClient::defaultBaseUrl(),
                 QStringLiteral("https://api.rentapc.online"));
        QCOMPARE(ControlPlaneClient::localBaseUrl(), QStringLiteral("http://127.0.0.1:8000"));
    }

    // V-REQ (ADR-0083 decision 1, AC1): every short control-plane request carries the 8 s
    // inactivity limit, a stalled request fails and drops the pooled connection, and the next
    // request goes out with the limit again. The push stream is deliberately excluded.
    void aStalledRequestTimesOutAndTheNextOneUsesAFreshConnection()
    {
        auto* network = new FakeNetworkAccessManager;
        ControlPlaneClient client;
        client.setNetworkAccessManager(network);
        client.setStreamNetworkAccessManager(network);
        client.setBaseUrl(QStringLiteral("http://control-plane.test"));

        QSignalSpy transportSpy(&client, &ControlPlaneClient::transportFailed);

        // A dead connection: no route at all (status 0, a network error).
        network->status = 0;
        bool firstDone = false;
        client.fetchMe([&firstDone](const ControlPlaneResult&) { firstDone = true; });
        QTRY_VERIFY(firstDone);
        QCOMPARE(client.connectionCacheClears(), 1);
        QCOMPARE(transportSpy.count(), 1);

        // The stalled request carried the 8 s inactivity limit.
        QCOMPARE(network->lastRequest.transferTimeoutAsDuration().count(), qint64(8000));

        // The next request goes out with the limit again, and no further drop on success.
        network->status = 200;
        network->body = QByteArrayLiteral("{\"id\":\"u-1\"}");
        bool secondDone = false;
        client.fetchMe([&secondDone](const ControlPlaneResult&) { secondDone = true; });
        QTRY_VERIFY(secondDone);
        QCOMPARE(network->lastRequest.transferTimeoutAsDuration().count(), qint64(8000));
        QCOMPARE(client.connectionCacheClears(), 1);

        // The push stream is excluded: it must not carry the inactivity limit.
        network->status = 200;
        network->body = QByteArrayLiteral("event: stream.hello\ndata: {}\n\n");
        QNetworkReply* stream = client.openAccountStream();
        QVERIFY(stream);
        QCOMPARE(network->lastRequest.transferTimeoutAsDuration().count(), qint64(0));
        stream->deleteLater();
    }

    // V-REQ (ADR-0083 decision 1, AC1): the 8 s limit is a real inactivity limit on a real socket,
    // not a fake manager's attribute. A loopback server accepts the request and withholds the
    // answer: the call fails at about 8 s, the pooled connection is dropped, and the next request
    // opens a fresh connection (the second accept), which answers 200. The failure is logged with
    // its route class and never the URL or the token.
    void aRealStalledConnectionFailsAtTheInactivityLimitAndTheNextRequestUsesAFreshConnection()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        int accepted = 0;
        QObject::connect(&server, &QTcpServer::newConnection, [&server, &accepted]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                const int index = ++accepted;
                if (index >= 2) {
                    // The fresh connection answers as soon as the request arrives.
                    auto answer = [socket]() {
                        socket->readAll();
                        const QByteArray body = QByteArrayLiteral("{\"id\":\"u-1\"}");
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                      "Content-Length: "
                                      + QByteArray::number(body.size())
                                      + "\r\nConnection: close\r\n\r\n" + body);
                        socket->flush();
                    };
                    QObject::connect(socket, &QTcpSocket::readyRead, socket, answer);
                    if (socket->bytesAvailable() > 0) {
                        answer();
                    }
                }
                // The first connection is accepted and deliberately left unanswered: this is the
                // stalled TCP connection the limit exists for.
            }
        });

        static QString captured;   // A function-local static is reachable from a non-capturing lambda.
        captured.clear();
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                if (message.contains(QStringLiteral("control-plane transport failure"))) {
                    captured.append(message);
                    captured.append(QLatin1Char('\n'));
                }
            });

        ControlPlaneClient client;   // its own real QNetworkAccessManager
        client.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));

        QSignalSpy transportSpy(&client, &ControlPlaneClient::transportFailed);

        QElapsedTimer elapsed;
        elapsed.start();
        bool firstDone = false;
        client.fetchMe([&firstDone](const ControlPlaneResult&) { firstDone = true; });
        QTRY_VERIFY_WITH_TIMEOUT(firstDone, 25000);
        const qint64 stalledMs = elapsed.elapsed();
        qInstallMessageHandler(previous);

        // The approved 8 s inactivity limit, not an immediate failure.
        QVERIFY2(stalledMs >= 7000, qPrintable(QStringLiteral("failed after %1 ms").arg(stalledMs)));
        QVERIFY2(stalledMs <= 15000, qPrintable(QStringLiteral("failed after %1 ms").arg(stalledMs)));
        QCOMPARE(transportSpy.count(), 1);
        QCOMPARE(client.connectionCacheClears(), 1);

        // The failure is logged with its route class, and never the URL, port or token.
        QVERIFY2(!captured.isEmpty(), "the transport failure was not logged");
        QVERIFY(captured.contains(QStringLiteral("route=")));
        QVERIFY(!captured.contains(QStringLiteral("127.0.0.1")));
        QVERIFY(!captured.contains(QString::number(server.serverPort())));

        // The pooled connection was dropped: the next request opens a fresh TCP connection (the
        // second accept) and succeeds.
        bool secondDone = false;
        bool secondOk = false;
        client.fetchMe([&secondDone, &secondOk](const ControlPlaneResult& result) {
            secondOk = result.ok;
            secondDone = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(secondDone, 25000);
        QVERIFY(secondOk);
        QCOMPARE(accepted, 2);
        QCOMPARE(client.connectionCacheClears(), 1);
    }

    // F2 repair (wave 21 cycle 2): Qt retains the HTTP status when the transfer dies after the
    // headers, so a body that stalls must not be judged by the retained status. The real server
    // here sends the headers and the first slice of a body that declares 4096 bytes, then sends
    // nothing: the 8 s inactivity limit must fail the call, log it and clear the pool, and the
    // next request must open a fresh TCP connection.
    void aBodyStallAfterTheHeadersIsATransportFailure()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        int accepted = 0;
        QObject::connect(&server, &QTcpServer::newConnection, [&server, &accepted]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                const int index = ++accepted;
                auto answer = [socket, index]() {
                    socket->readAll();
                    if (index == 1) {
                        // Headers first, then a body that stalls short of its declared length.
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                      "Content-Length: 4096\r\n\r\n{\"id\":\"u-");
                        socket->flush();
                    } else {
                        const QByteArray body = QByteArrayLiteral("{\"id\":\"u-1\"}");
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                      "Content-Length: "
                                      + QByteArray::number(body.size())
                                      + "\r\nConnection: close\r\n\r\n" + body);
                        socket->flush();
                    }
                };
                QObject::connect(socket, &QTcpSocket::readyRead, socket, answer);
                if (socket->bytesAvailable() > 0) {
                    answer();
                }
            }
        });

        static QString captured;   // A function-local static is reachable from a non-capturing lambda.
        captured.clear();
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                if (message.contains(QStringLiteral("control-plane transport failure"))) {
                    captured.append(message);
                    captured.append(QLatin1Char('\n'));
                }
            });

        ControlPlaneClient client;   // its own real QNetworkAccessManager
        client.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));

        QSignalSpy transportSpy(&client, &ControlPlaneClient::transportFailed);

        QElapsedTimer elapsed;
        elapsed.start();
        bool firstDone = false;
        ControlPlaneResult first;
        client.fetchMe([&firstDone, &first](const ControlPlaneResult& result) {
            first = result;
            firstDone = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(firstDone, 25000);
        const qint64 stalledMs = elapsed.elapsed();
        qInstallMessageHandler(previous);

        // The approved 8 s inactivity limit ended it, exactly like the header-less stall.
        QVERIFY2(stalledMs >= 7000, qPrintable(QStringLiteral("failed after %1 ms").arg(stalledMs)));
        QVERIFY2(stalledMs <= 15000, qPrintable(QStringLiteral("failed after %1 ms").arg(stalledMs)));
        QVERIFY2(!first.ok, "a body that stalls is not a success, whatever status the headers carried");
        QCOMPARE(first.statusCode, 0);
        QCOMPARE(transportSpy.count(), 1);
        QCOMPARE(client.connectionCacheClears(), 1);
        QVERIFY2(!captured.isEmpty(), "the transport failure was not logged");
        QVERIFY(captured.contains(QStringLiteral("route=")));
        QVERIFY(!captured.contains(QStringLiteral("127.0.0.1")));
        QVERIFY(!captured.contains(QString::number(server.serverPort())));

        // The pool was cleared: the next request opens a fresh TCP connection (the second
        // accept) and succeeds.
        bool secondDone = false;
        bool secondOk = false;
        client.fetchMe([&secondDone, &secondOk](const ControlPlaneResult& result) {
            secondOk = result.ok;
            secondDone = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(secondDone, 25000);
        QVERIFY(secondOk);
        QCOMPARE(accepted, 2);
        QCOMPARE(client.connectionCacheClears(), 1);
    }

    // F2 repair (wave 21 cycle 2): the bytes the peer sent parse as a complete JSON object, but
    // the body declared 4096 bytes and the peer closed after ten. Qt keeps the 200 and reports
    // the close as a transport error; the call must still be unsuccessful, logged and the pool
    // dropped. The same test pins the preserved behaviour: a genuine HTTP content refusal on the
    // fresh connection stays an HTTP failure, not a transport failure.
    void aPrematureBodyCloseWithACompleteJsonPrefixIsATransportFailure()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        int accepted = 0;
        QObject::connect(&server, &QTcpServer::newConnection, [&server, &accepted]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                const int index = ++accepted;
                auto answer = [socket, index]() {
                    socket->readAll();
                    if (index == 1) {
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                      "Content-Length: 4096\r\n\r\n{\"id\":\"u-1\"}");
                        socket->flush();
                        socket->disconnectFromHost();
                    } else {
                        const QByteArray body = QByteArrayLiteral(
                            "{\"error\":\"No such resource.\",\"reference\":\"SH-4F7KQ2\"}");
                        socket->write("HTTP/1.1 404 Not Found\r\nContent-Type: application/json\r\n"
                                      "Content-Length: "
                                      + QByteArray::number(body.size())
                                      + "\r\nConnection: close\r\n\r\n" + body);
                        socket->flush();
                        socket->disconnectFromHost();
                    }
                };
                QObject::connect(socket, &QTcpSocket::readyRead, socket, answer);
                if (socket->bytesAvailable() > 0) {
                    answer();
                }
            }
        });

        static QString captured;   // A function-local static is reachable from a non-capturing lambda.
        captured.clear();
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                if (message.contains(QStringLiteral("control-plane transport failure"))) {
                    captured.append(message);
                    captured.append(QLatin1Char('\n'));
                }
            });

        ControlPlaneClient client;   // its own real QNetworkAccessManager
        client.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));

        QSignalSpy transportSpy(&client, &ControlPlaneClient::transportFailed);

        QElapsedTimer elapsed;
        elapsed.start();
        bool firstDone = false;
        ControlPlaneResult first;
        client.fetchMe([&firstDone, &first](const ControlPlaneResult& result) {
            first = result;
            firstDone = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(firstDone, 25000);
        const qint64 closeMs = elapsed.elapsed();
        qInstallMessageHandler(previous);

        // The peer closed; no inactivity wait was needed to catch it.
        QVERIFY2(closeMs < 7000, qPrintable(QStringLiteral("failed after %1 ms").arg(closeMs)));
        QVERIFY2(!first.ok,
                 "a body shorter than its declared length is not a success, even when the bytes "
                 "received parse as JSON");
        QCOMPARE(first.statusCode, 0);
        QCOMPARE(transportSpy.count(), 1);
        QCOMPARE(client.connectionCacheClears(), 1);
        QVERIFY2(!captured.isEmpty(), "the transport failure was not logged");
        QVERIFY(captured.contains(QStringLiteral("route=")));
        QVERIFY(!captured.contains(QStringLiteral("127.0.0.1")));
        QVERIFY(!captured.contains(QString::number(server.serverPort())));

        // Preserved: the next request (fresh connection) gets a genuine 404 from the control
        // plane - unsuccessful with the status and error retained, and no transport treatment.
        bool secondDone = false;
        ControlPlaneResult second;
        client.fetchMe([&secondDone, &second](const ControlPlaneResult& result) {
            second = result;
            secondDone = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(secondDone, 25000);
        QVERIFY(!second.ok);
        QCOMPARE(second.statusCode, 404);
        QCOMPARE(second.error, QStringLiteral("No such resource."));
        QCOMPARE(accepted, 2);
        QCOMPARE(transportSpy.count(), 1);
        QCOMPARE(client.connectionCacheClears(), 1);
    }

    // --- CUST-26 / CONT-02: the anonymous public content read (ADR-0160, contract 3.46.0) -----

    void publicContent_isAnAnonymousGetThatKeepsNoCacheAndCarriesNoCredential()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        client.setAccessToken(QStringLiteral("opaque-access-token"));
        fake->status = 200;
        fake->body = QByteArrayLiteral(
            "{\"slots\":{\"client.support_hours\":{\"is_open\":true,"
            "\"next_change_at\":\"2026-11-30T01:00:00+03:00\"}},\"faq\":[]}");

        int calls = 0;
        ControlPlaneResult first;
        client.fetchPublicContent([&](const ControlPlaneResult& result) {
            first = result;
            ++calls;
        });
        QTRY_COMPARE(calls, 1);
        QVERIFY(first.ok);
        QCOMPARE(fake->lastMethod, QByteArrayLiteral("GET"));
        QCOMPARE(fake->lastPath, QStringLiteral("/api/content"));
        QVERIFY(fake->lastQuery.isEmpty());
        QVERIFY(fake->lastBody.isEmpty());
        QVERIFY2(fake->lastRequest.rawHeader("Authorization").isEmpty(),
                 "the public content route is anonymous: a stored credential is never attached");
        QVERIFY(fake->lastRequest.rawHeader("Cookie").isEmpty());
        QCOMPARE(fake->lastRequest.attribute(QNetworkRequest::CookieLoadControlAttribute)
                     .value<QNetworkRequest::LoadControl>(),
                 QNetworkRequest::Manual);
        QCOMPARE(fake->lastRequest.attribute(QNetworkRequest::CookieSaveControlAttribute)
                     .value<QNetworkRequest::LoadControl>(),
                 QNetworkRequest::Manual);
        QCOMPARE(fake->lastRequest.attribute(QNetworkRequest::AuthenticationReuseAttribute)
                     .value<QNetworkRequest::LoadControl>(),
                 QNetworkRequest::Manual);

        // No-store is honoured by holding nothing: the next Home entry asks the wire again.
        ControlPlaneResult second;
        client.fetchPublicContent([&](const ControlPlaneResult& result) {
            second = result;
            ++calls;
        });
        QTRY_COMPARE(calls, 2);
        QVERIFY(second.ok);
        QCOMPARE(fake->paths.count(QStringLiteral("/api/content")), 2);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/content"));
    }

    void publicContent_parsesTheThreeClientSlotsAndIgnoresEverythingElse()
    {
        const QByteArray body = QByteArrayLiteral(R"({
            "slots": {
                "site.banner": {"en": "website only", "ar": "الموقع فقط"},
                "client.greeting": {"en": "Welcome back.", "ar": "مرحبا بعودتك."},
                "client.notice": {"en": "", "ar": ""},
                "client.support_hours": {
                    "is_open": false,
                    "next_change_at": "2026-11-30T09:00:00+03:00",
                    "copy": {"en": "Support opens at 09:00.", "ar": "يفتح الدعم الساعة 09:00."},
                    "holiday_override": {"en": "Holiday hours: 09:00 to 22:00.",
                                         "ar": "ساعات العطلة: من 09:00 إلى 22:00."}
                }
            },
            "faq": [
                {"question": {"en": "How do I pay?", "ar": "كيف أدفع؟"},
                 "answer": {"en": "By CliQ.", "ar": "عبر كليك."}}
            ]
        })");

        PublicContent content;
        QVERIFY(PublicContent::parse(QJsonDocument::fromJson(body).object(), &content));

        QVERIFY(content.greeting.present);
        QCOMPARE(content.greeting.en, QStringLiteral("Welcome back."));
        QCOMPARE(content.greeting.ar, QString::fromUtf8("مرحبا بعودتك."));

        // A present pair whose strings are empty is authored content, carried exactly as empty.
        QVERIFY(content.notice.present);
        QVERIFY(content.notice.en.isEmpty());
        QVERIFY(content.notice.ar.isEmpty());

        QVERIFY(content.supportHours.present);
        QCOMPARE(content.supportHours.isOpen, false);
        // The offset-bearing instant is retained verbatim: nothing converts it to PC time.
        QCOMPARE(content.supportHours.nextChangeAt,
                 QStringLiteral("2026-11-30T09:00:00+03:00"));
        QVERIFY(content.supportHours.copy.present);
        QCOMPARE(content.supportHours.copy.en, QStringLiteral("Support opens at 09:00."));
        QVERIFY(content.supportHours.holidayOverride.present);
        QCOMPARE(content.supportHours.holidayOverride.en,
                 QStringLiteral("Holiday hours: 09:00 to 22:00."));
    }

    void publicContent_anAbsentKeyIsAbsentAndNeverBecomesFallbackText()
    {
        const QByteArray body = QByteArrayLiteral(R"({
            "slots": {
                "client.support_hours": {"is_open": true,
                                         "next_change_at": "2026-11-30T01:00:00+03:00"}
            },
            "faq": []
        })");

        PublicContent content;
        QVERIFY(PublicContent::parse(QJsonDocument::fromJson(body).object(), &content));

        QVERIFY2(!content.greeting.present, "an absent greeting is absent, never invented");
        QVERIFY(content.greeting.en.isEmpty());
        QVERIFY(!content.notice.present);
        QVERIFY(content.supportHours.present);
        QCOMPARE(content.supportHours.isOpen, true);
        QVERIFY2(!content.supportHours.copy.present,
                 "copy is optional and absent means no authored hours copy");
        QVERIFY(!content.supportHours.holidayOverride.present);
    }

    void publicContent_ignoredSlotsAndFaqAreNeverValidatedNeitherConsumed()
    {
        // RentaPC reads three keys. A malformed website slot or FAQ must not fail the read,
        // because none of it is the client's to draw.
        const QByteArray body = QByteArrayLiteral(R"({
            "slots": {
                "site.banner": "not an object",
                "site.package.starter.blurb": {"en": 5},
                "unknown.slot": null,
                "client.support_hours": {"is_open": true,
                                         "next_change_at": "2026-11-30T01:00:00+03:00"}
            },
            "faq": "not an array"
        })");

        PublicContent content;
        QVERIFY(PublicContent::parse(QJsonDocument::fromJson(body).object(), &content));
        QVERIFY(!content.greeting.present);
        QVERIFY(!content.notice.present);
        QCOMPARE(content.supportHours.nextChangeAt,
                 QStringLiteral("2026-11-30T01:00:00+03:00"));
    }

    void publicContent_rejectsNullAndMalformedRequiredData_data()
    {
        QTest::addColumn<QByteArray>("body");

        const QByteArray support =
            QByteArrayLiteral("\"client.support_hours\":{\"is_open\":true,"
                              "\"next_change_at\":\"2026-11-30T01:00:00+03:00\"}");

        QTest::newRow("no-slots")
            << QByteArrayLiteral("{}");
        QTest::newRow("slots-not-an-object")
            << QByteArrayLiteral("{\"slots\": []}");
        QTest::newRow("no-support-hours")
            << QByteArrayLiteral("{\"slots\": {}}");
        QTest::newRow("greeting-missing-ar")
            << QByteArrayLiteral("{\"slots\": {\"client.greeting\": {\"en\": \"hello\"}, ")
                   + support + QByteArrayLiteral("}}");
        QTest::newRow("greeting-null")
            << QByteArrayLiteral("{\"slots\": {\"client.greeting\": null, ") + support
                   + QByteArrayLiteral("}}");
        QTest::newRow("greeting-not-a-string")
            << QByteArrayLiteral("{\"slots\": {\"client.greeting\": {\"en\": 5, \"ar\": \"\"}, ")
                   + support + QByteArrayLiteral("}}");
        QTest::newRow("notice-not-an-object")
            << QByteArrayLiteral("{\"slots\": {\"client.notice\": \"hello\", ") + support
                   + QByteArrayLiteral("}}");
        QTest::newRow("support-is-open-not-a-boolean")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": \"true\","
                   "\"next_change_at\": \"2026-11-30T01:00:00+03:00\"}}}");
        QTest::newRow("support-time-missing")
            << QByteArrayLiteral("{\"slots\": {\"client.support_hours\": {\"is_open\": true}}}");
        QTest::newRow("support-time-empty")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"\"}}}");
        QTest::newRow("support-time-invalid-date-time")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"2026-02-30T25:61:00+03:00\"}}}");
        QTest::newRow("support-time-missing-offset")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"2026-11-30T01:00:00\"}}}");
        QTest::newRow("support-time-not-a-timestamp")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"tomorrow\"}}}");
        QTest::newRow("support-time-hour-24")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"2026-11-30T24:00:00+03:00\"}}}");
        QTest::newRow("support-copy-incomplete")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"2026-11-30T01:00:00+03:00\","
                   "\"copy\": {\"en\": \"Only English\"}}}}");
        QTest::newRow("holiday-override-not-a-pair")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"2026-11-30T01:00:00+03:00\","
                   "\"holiday_override\": \"Holiday\"}}}");
    }

    void publicContent_rejectsNullAndMalformedRequiredData()
    {
        QFETCH(QByteArray, body);
        PublicContent content;
        QVERIFY2(!PublicContent::parse(QJsonDocument::fromJson(body).object(), &content),
                 "a present slot that breaks the frozen shape is rejected, never drawn as fact");
    }

    void publicContent_acceptsValidSupportInstants_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("support-time-midnight-zero")
            << QByteArrayLiteral(
                   "{\"slots\": {\"client.support_hours\": {\"is_open\": true,"
                   "\"next_change_at\": \"2026-11-30T00:00:00+03:00\"}}}");
    }

    void publicContent_acceptsValidSupportInstants()
    {
        QFETCH(QByteArray, body);
        PublicContent content;
        QVERIFY2(PublicContent::parse(QJsonDocument::fromJson(body).object(), &content),
                 "a valid offset-bearing RFC 3339 instant is accepted");
        QCOMPARE(content.supportHours.nextChangeAt,
                 QStringLiteral("2026-11-30T00:00:00+03:00"));
    }

    void publicContent_transportFailureIsReportedAndCarriesNoContent()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 0;   // the transport never produced a response

        bool called = false;
        ControlPlaneResult captured;
        client.fetchPublicContent([&](const ControlPlaneResult& result) {
            captured = result;
            called = true;
        });
        QTRY_COMPARE(called, true);
        QVERIFY(!captured.ok);
        QCOMPARE(captured.statusCode, 0);
    }

    // v3.1 lane 6, A35: a record without an account matches no sign-in and would never be sent.
    void anEndWithoutAnAccountIsNotStored()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        EndReport stop;
        stop.hasHold = true;
        for (const EndDelivery delivery : { EndDelivery::Legacy, EndDelivery::Protected,
                                            EndDelivery::Active, EndDelivery::WaitingRelease }) {
            QVERIFY(!outbox.put(QStringLiteral("s-none"), QString(), false, stop, delivery));
        }
        QVERIFY(QDir(dir.path()).entryList(QDir::Files).isEmpty());
        QVERIFY(!outbox.hasQueued(QStringLiteral("s-none")));
    }

    // --- 08-17 (contract 3.65.0, B7): the disclosed boot Cancel marker -----------------------

    // The strict-Cancel journal carries the boot indicator only when it was explicitly recorded:
    // an old or unmarked record keeps its exact old shape, a marked one replays its own session id
    // and a real JSON boolean true, and every other stored value reads back unmarked.
    void cancelJournalKeepsOnlyAnExplicitBooleanBootMarker()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-1");

        QVERIFY(outbox.putCancel(QStringLiteral("s-old"), account));
        QFile oldFile(QDir(dir.path()).filePath(QStringLiteral("cancel/acct-1/s-old.json")));
        QVERIFY(oldFile.open(QIODevice::ReadOnly));
        const QJsonObject oldObject = QJsonDocument::fromJson(oldFile.readAll()).object();
        QCOMPARE(oldObject.size(), 2);
        QCOMPARE(oldObject.value(QStringLiteral("account_id")).toString(), account);
        QCOMPARE(oldObject.value(QStringLiteral("session_id")).toString(), QStringLiteral("s-old"));
        QVERIFY(!oldObject.contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        QVERIFY(outbox.putCancel(QStringLiteral("s-boot"), account, true));
        QFile bootFile(QDir(dir.path()).filePath(QStringLiteral("cancel/acct-1/s-boot.json")));
        QVERIFY(bootFile.open(QIODevice::ReadOnly));
        const QJsonValue stored =
            QJsonDocument::fromJson(bootFile.readAll()).object()
                .value(QStringLiteral("boot_cancel_minimum_disclosed"));
        QVERIFY(stored.isBool());
        QCOMPARE(stored.toBool(), true);

        const auto findEntry = [](const QList<EndOutbox::CancelEntry>& entries,
                                  const QString& sessionId) {
            for (const EndOutbox::CancelEntry& entry : entries) {
                if (entry.sessionId == sessionId) {
                    return entry;
                }
            }
            return EndOutbox::CancelEntry();
        };
        QList<EndOutbox::CancelEntry> entries = outbox.cancelEntriesForAccount(account);
        QCOMPARE(entries.size(), 2);
        const EndOutbox::CancelEntry boot = findEntry(entries, QStringLiteral("s-boot"));
        QCOMPARE(boot.sessionId, QStringLiteral("s-boot"));
        QCOMPARE(boot.bootCancelMinimumDisclosed, true);
        const EndOutbox::CancelEntry old = findEntry(entries, QStringLiteral("s-old"));
        QCOMPARE(old.sessionId, QStringLiteral("s-old"));
        QCOMPARE(old.bootCancelMinimumDisclosed, false);

        // A legacy on-disk record (no marker key) and a record carrying any non-boolean value stay
        // unmarked: only the JSON literal `true` is consent.
        const QList<QByteArray> nonBoolean = {
            QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-legacy\"}"),
            QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-str\","
                              "\"boot_cancel_minimum_disclosed\":\"true\"}"),
            QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-num\","
                              "\"boot_cancel_minimum_disclosed\":1}"),
            QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-null\","
                              "\"boot_cancel_minimum_disclosed\":null}"),
            QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-false\","
                              "\"boot_cancel_minimum_disclosed\":false}")
        };
        for (const QByteArray& bytes : nonBoolean) {
            const QString id = QJsonDocument::fromJson(bytes).object()
                                   .value(QStringLiteral("session_id")).toString();
            QFile record(QDir(dir.path()).filePath(
                QStringLiteral("cancel/acct-1/%1.json").arg(id)));
            QVERIFY(record.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(record.write(bytes), bytes.size());
            record.close();
        }
        entries = outbox.cancelEntriesForAccount(account);
        for (const QString& id : { QStringLiteral("s-legacy"), QStringLiteral("s-str"),
                                   QStringLiteral("s-num"), QStringLiteral("s-null"),
                                   QStringLiteral("s-false") }) {
            const EndOutbox::CancelEntry entry = findEntry(entries, id);
            QCOMPARE(entry.sessionId, id);
            QCOMPARE(entry.bootCancelMinimumDisclosed, false);
        }
        QCOMPARE(findEntry(entries, QStringLiteral("s-boot")).bootCancelMinimumDisclosed, true);
    }

    // The End journal stores the boot release marker only on a true Hold, and only a stored JSON
    // boolean true beside a true Hold reads back as marked.
    void endJournalKeepsTheBootMarkerOnlyOnATrueHold()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-1");

        EndReport release;
        release.customerQuit = true;
        release.hasHold = true;
        release.hold = true;
        release.holdMinutes = -1;
        release.bootCancelMinimumDisclosed = true;
        QVERIFY(outbox.put(QStringLiteral("s-release"), account, false, release,
                           EndDelivery::Legacy));
        QFile releaseFile(QDir(dir.path()).filePath(QStringLiteral("s-release.json")));
        QVERIFY(releaseFile.open(QIODevice::ReadOnly));
        const QJsonObject report = QJsonDocument::fromJson(releaseFile.readAll()).object()
                                       .value(QStringLiteral("report")).toObject();
        QCOMPARE(report.value(QStringLiteral("boot_cancel_minimum_disclosed")),
                 QJsonValue(true));

        EndReport plain;
        plain.customerQuit = true;
        plain.hasHold = true;
        plain.hold = true;
        plain.holdMinutes = -1;
        QVERIFY(outbox.put(QStringLiteral("s-plain"), account, false, plain,
                           EndDelivery::Legacy));
        QFile plainFile(QDir(dir.path()).filePath(QStringLiteral("s-plain.json")));
        QVERIFY(plainFile.open(QIODevice::ReadOnly));
        const QJsonObject plainReport = QJsonDocument::fromJson(plainFile.readAll()).object()
                                            .value(QStringLiteral("report")).toObject();
        QVERIFY(!plainReport.contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        const QList<EndOutbox::Entry> entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 2);
        bool sawRelease = false;
        bool sawPlain = false;
        for (const EndOutbox::Entry& entry : entries) {
            if (entry.sessionId == QStringLiteral("s-release")) {
                sawRelease = true;
                QVERIFY(entry.report.hasHold);
                QVERIFY(entry.report.hold);
                QCOMPARE(entry.report.bootCancelMinimumDisclosed, true);
            } else if (entry.sessionId == QStringLiteral("s-plain")) {
                sawPlain = true;
                QCOMPARE(entry.report.bootCancelMinimumDisclosed, false);
            }
        }
        QVERIFY(sawRelease);
        QVERIFY(sawPlain);

        // Non-boolean values and a marker stored without a true Hold never read back marked.
        QFile spoofed(QDir(dir.path()).filePath(QStringLiteral("s-spoofed.json")));
        QVERIFY(spoofed.open(QIODevice::WriteOnly | QIODevice::Truncate));
        spoofed.write(QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-spoofed\",\"failed\":false,"
            "\"report\":{\"customer_quit\":true,\"hold\":true,"
            "\"boot_cancel_minimum_disclosed\":\"true\"}}"));
        spoofed.close();
        QFile noHold(QDir(dir.path()).filePath(QStringLiteral("s-nohold.json")));
        QVERIFY(noHold.open(QIODevice::WriteOnly | QIODevice::Truncate));
        noHold.write(QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-nohold\",\"failed\":false,"
            "\"report\":{\"customer_quit\":true,"
            "\"boot_cancel_minimum_disclosed\":true}}"));
        noHold.close();
        for (const EndOutbox::Entry& entry : outbox.entriesForAccount(account)) {
            if (entry.sessionId == QStringLiteral("s-spoofed")
                || entry.sessionId == QStringLiteral("s-nohold")) {
                QCOMPARE(entry.report.bootCancelMinimumDisclosed, false);
            }
        }
    }

    // The boot Cancel marker is emitted only on an explicit request, only beside `hold: true` on
    // the eligible `/end` or strict `/cancel` body: guarded, failed, active, Stop and unmarked
    // shapes never carry it.
    void bootCancelMarkerRidesOnlyTheEligibleEndAndCancelBodies()
    {
        EndReport release;
        release.customerQuit = true;
        release.hasHold = true;
        release.hold = true;
        release.holdMinutes = -1;
        release.bootCancelMinimumDisclosed = true;

        const QJsonObject endBody = QJsonDocument::fromJson(
            ControlPlaneClient::buildEndRequest(false, release)).object();
        QCOMPARE(endBody.size(), 2);
        QCOMPARE(endBody.value(QStringLiteral("hold")).toBool(), true);
        QCOMPARE(endBody.value(QStringLiteral("boot_cancel_minimum_disclosed")),
                 QJsonValue(true));

        const QJsonObject protectedBody = QJsonDocument::fromJson(
            ControlPlaneClient::buildProtectedEndRequest(false, release)).object();
        QCOMPARE(protectedBody.size(), 1);
        QCOMPARE(protectedBody.value(QStringLiteral("hold")).toBool(), true);
        QVERIFY(!protectedBody.contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        EndReport active = release;
        active.activeTerms = true;
        const QJsonObject activeBody = QJsonDocument::fromJson(
            ControlPlaneClient::buildActiveEndRequest(false, active)).object();
        QCOMPARE(activeBody.value(QStringLiteral("active_end_confirmed")).toBool(), true);
        QVERIFY(!activeBody.contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        EndReport failedRelease = release;
        failedRelease.customerQuit = false;
        const QJsonObject failedBody = QJsonDocument::fromJson(
            ControlPlaneClient::buildEndRequest(true, failedRelease)).object();
        QCOMPARE(failedBody.value(QStringLiteral("failed")).toBool(), true);
        QVERIFY(!failedBody.contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        EndReport stop;
        stop.customerQuit = true;
        stop.hasHold = true;
        stop.hold = false;
        stop.bootCancelMinimumDisclosed = true;
        QCOMPARE(ControlPlaneClient::buildEndRequest(false, stop),
                 QByteArrayLiteral("{\"hold\":false}"));

        EndReport plainHold;
        plainHold.customerQuit = true;
        plainHold.hasHold = true;
        plainHold.hold = true;
        QCOMPARE(ControlPlaneClient::buildEndRequest(false, plainHold),
                 QByteArrayLiteral("{\"hold\":true}"));

        // On the wire: `/end` carries it when asked; `/end-before-stream` and Active never do.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool done = false;
        client.endSession(QStringLiteral("s-boot"), false, release,
                          [&done](const ControlPlaneResult&) { done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/s-boot/end"));
        QCOMPARE(QJsonDocument::fromJson(fake->lastBody).object()
                     .value(QStringLiteral("boot_cancel_minimum_disclosed")),
                 QJsonValue(true));

        done = false;
        client.endBeforeStream(QStringLiteral("s-boot"), false, release,
                               [&done](const ControlPlaneResult&) { done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/s-boot/end-before-stream"));
        QVERIFY(!QJsonDocument::fromJson(fake->lastBody).object()
                     .contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        done = false;
        fake->status = 202;
        client.endSessionWithDelivery(QStringLiteral("s-boot"), false, active,
                                      EndDelivery::Active,
                                      [&done](const ControlPlaneResult&) { done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/s-boot/end"));
        const QJsonObject activeWire = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(activeWire.value(QStringLiteral("active_end_confirmed")).toBool(), true);
        QVERIFY(!activeWire.contains(QStringLiteral("boot_cancel_minimum_disclosed")));
    }

    // The strict Cancel body stays empty for every existing caller and carries the marker only
    // when the caller explicitly requests it.
    void cancelSessionCarriesTheBootMarkerOnlyWhenAsked()
    {
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 200;
        fake->body = okBody();

        bool done = false;
        client.cancelSession(QStringLiteral("s-queue"),
                             [&done](ControlPlaneClient::CancelOutcome) { done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/s-queue/cancel"));
        QVERIFY(QJsonDocument::fromJson(fake->lastBody).object().isEmpty());

        done = false;
        client.cancelSession(QStringLiteral("s-boot"),
                             [&done](ControlPlaneClient::CancelOutcome) { done = true; },
                             true);
        QTRY_VERIFY(done);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/s-boot/cancel"));
        QCOMPARE(fake->lastBody,
                 QByteArrayLiteral("{\"boot_cancel_minimum_disclosed\":true}"));

        done = false;
        client.cancelSession(QStringLiteral("s-free"),
                             [&done](ControlPlaneClient::CancelOutcome) { done = true; },
                             false);
        QTRY_VERIFY(done);
        QVERIFY(QJsonDocument::fromJson(fake->lastBody).object().isEmpty());
    }

    // 08-27 T1 (WR-02): a recovered waiting seat's confirmed End hold journals its own
    // `.waiting-release` sibling, reads back as WaitingRelease with the exact boot marker and no
    // ACTIVE consent, and `remove`/`hasQueued` cover it alongside `.json` and `.protected`.
    void waitingReleaseJournalIsDistinctAndRetiresByRemove()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-1");

        EndReport boot;
        boot.customerQuit = true;
        boot.hasHold = true;
        boot.hold = true;
        boot.holdMinutes = -1;
        boot.bootCancelMinimumDisclosed = true;
        QVERIFY(outbox.put(QStringLiteral("s-wboot"), account, false, boot,
                           EndDelivery::WaitingRelease));
        const QString bootPath =
            QDir(dir.path()).filePath(QStringLiteral("s-wboot.waiting-release"));
        QVERIFY2(QFile::exists(bootPath), "a WaitingRelease record writes .waiting-release");
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-wboot.json"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-wboot.protected"))));
        QVERIFY(outbox.hasQueued(QStringLiteral("s-wboot")));
        {
            QFile file(bootPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
            QCOMPARE(object.value(QStringLiteral("delivery")).toString(),
                     QStringLiteral("waiting_release"));
            QVERIFY(!object.contains(QStringLiteral("active_end_confirmed")));
            const QJsonObject report = object.value(QStringLiteral("report")).toObject();
            QCOMPARE(report.value(QStringLiteral("hold")).toBool(), true);
            QVERIFY(!report.contains(QStringLiteral("hold_minutes")));
            QVERIFY(!report.contains(QStringLiteral("hold_minimum_disclosed")));
            QCOMPARE(report.value(QStringLiteral("boot_cancel_minimum_disclosed")),
                     QJsonValue(true));
        }

        EndReport queue = boot;
        queue.bootCancelMinimumDisclosed = false;
        QVERIFY(outbox.put(QStringLiteral("s-wqueue"), account, false, queue,
                           EndDelivery::WaitingRelease));
        const QString queuePath =
            QDir(dir.path()).filePath(QStringLiteral("s-wqueue.waiting-release"));
        QVERIFY(QFile::exists(queuePath));
        {
            QFile file(queuePath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
            QVERIFY(!object.contains(QStringLiteral("active_end_confirmed")));
            const QJsonObject report = object.value(QStringLiteral("report")).toObject();
            QVERIFY(!report.contains(QStringLiteral("boot_cancel_minimum_disclosed")));
        }

        const QList<EndOutbox::Entry> entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 2);
        bool sawBoot = false;
        bool sawQueue = false;
        for (const EndOutbox::Entry& entry : entries) {
            QCOMPARE(entry.delivery, EndDelivery::WaitingRelease);
            QVERIFY(!entry.report.activeTerms);
            if (entry.sessionId == QStringLiteral("s-wboot")) {
                sawBoot = true;
                QVERIFY(entry.report.hasHold);
                QVERIFY(entry.report.hold);
                QCOMPARE(entry.report.holdMinutes, -1);
                QCOMPARE(entry.report.bootCancelMinimumDisclosed, true);
                QCOMPARE(entry.path, bootPath);
            } else if (entry.sessionId == QStringLiteral("s-wqueue")) {
                sawQueue = true;
                QCOMPARE(entry.report.bootCancelMinimumDisclosed, false);
            }
        }
        QVERIFY(sawBoot);
        QVERIFY(sawQueue);

        outbox.remove(QStringLiteral("s-wqueue"));
        QVERIFY(!QFile::exists(queuePath));
        QVERIFY(!outbox.hasQueued(QStringLiteral("s-wqueue")));
        QVERIFY(outbox.hasQueued(QStringLiteral("s-wboot")));
        outbox.remove(QStringLiteral("s-wboot"));
        QVERIFY(!QFile::exists(bootPath));
        QVERIFY(!outbox.hasQueued(QStringLiteral("s-wboot")));
        QVERIFY(outbox.entriesForAccount(account).isEmpty());
    }

    // 08-27 T1: a `.waiting-release` file that is malformed or carries ACTIVE consent is ignored
    // (counted unreadable), never downgraded to Protected or upgraded to Active.
    void malformedWaitingReleaseRecordsAreIgnoredNotDowngraded()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-1");

        const auto writeRecord = [&](const QString& sessionId, const QByteArray& bytes) {
            QFile file(QDir(dir.path()).filePath(sessionId + QStringLiteral(".waiting-release")));
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(file.write(bytes), bytes.size());
            file.close();
        };
        writeRecord(QStringLiteral("s-wfailed"),
                    QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-wfailed\","
                                      "\"failed\":true,\"delivery\":\"waiting_release\","
                                      "\"report\":{\"customer_quit\":true,\"hold\":true}}"));
        writeRecord(QStringLiteral("s-wnohold"),
                    QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-wnohold\","
                                      "\"failed\":false,\"delivery\":\"waiting_release\","
                                      "\"report\":{\"customer_quit\":true,\"hold\":false}}"));
        writeRecord(QStringLiteral("s-wlength"),
                    QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-wlength\","
                                      "\"failed\":false,\"delivery\":\"waiting_release\","
                                      "\"report\":{\"customer_quit\":true,\"hold\":true,"
                                      "\"hold_minutes\":5}}"));
        writeRecord(QStringLiteral("s-wactive"),
                    QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-wactive\","
                                      "\"failed\":false,\"delivery\":\"waiting_release\","
                                      "\"active_end_confirmed\":true,"
                                      "\"report\":{\"customer_quit\":true,\"hold\":true}}"));
        writeRecord(QStringLiteral("s-wdelivery"),
                    QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-wdelivery\","
                                      "\"failed\":false,\"delivery\":\"protected\","
                                      "\"report\":{\"customer_quit\":true,\"hold\":true}}"));
        writeRecord(QStringLiteral("s-wplain"),
                    QByteArrayLiteral("{\"account_id\":\"acct-1\",\"session_id\":\"s-wplain\","
                                      "\"failed\":false,\"delivery\":\"waiting_release\","
                                      "\"report\":{\"customer_quit\":true}}"));

        EndReport good;
        good.customerQuit = true;
        good.hasHold = true;
        good.hold = true;
        good.holdMinutes = -1;
        QVERIFY(outbox.put(QStringLiteral("s-wgood"), account, false, good,
                           EndDelivery::WaitingRelease));

        int unreadableCount = 0;
        outbox.setObserver([&unreadableCount](const QString& event, const QString&, int count) {
            if (event == QLatin1String("unreadable")) {
                unreadableCount = count;
            }
        });
        const QList<EndOutbox::Entry> entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().sessionId, QStringLiteral("s-wgood"));
        QCOMPARE(entries.first().delivery, EndDelivery::WaitingRelease);
        QCOMPARE(unreadableCount, 6);
    }

    // 08-27 T1: sibling coalescing keeps Active > WaitingRelease > Protected > Legacy, and
    // removeIfMatches retires exact-path siblings while a replaced winner is left alone.
    void waitingReleaseOutranksProtectedYieldsToActiveAndRetiresExactSiblings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const auto writeSibling = [&](const QString& fileName, const QByteArray& bytes) {
            QFile file(QDir(dir.path()).filePath(fileName));
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(file.write(bytes), bytes.size());
            file.close();
        };
        const QByteArray legacyJson = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-mix\",\"failed\":true,"
            "\"report\":{\"stage\":\"connecting\",\"customer_quit\":false}}");
        const QByteArray legacyJsonLeg = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-leg\",\"failed\":true,"
            "\"report\":{\"stage\":\"connecting\",\"customer_quit\":false}}");
        const QByteArray protectedMix = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-mix\",\"failed\":false,"
            "\"delivery\":\"protected\",\"report\":{\"customer_quit\":true,\"hold\":true}}");
        const QByteArray waitingMix = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-mix\",\"failed\":false,"
            "\"delivery\":\"waiting_release\",\"report\":{\"customer_quit\":true,\"hold\":true}}");
        const QByteArray waitingAct = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-act\",\"failed\":false,"
            "\"delivery\":\"waiting_release\",\"report\":{\"customer_quit\":true,\"hold\":true}}");
        const QByteArray activeAct = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-act\",\"failed\":false,"
            "\"delivery\":\"active\",\"active_end_confirmed\":true,"
            "\"report\":{\"customer_quit\":true,\"hold\":true}}");
        const QByteArray waitingLeg = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-leg\",\"failed\":false,"
            "\"delivery\":\"waiting_release\",\"report\":{\"customer_quit\":true,\"hold\":true}}");

        writeSibling(QStringLiteral("s-mix.json"), legacyJson);
        writeSibling(QStringLiteral("s-mix.protected"), protectedMix);
        writeSibling(QStringLiteral("s-mix.waiting-release"), waitingMix);
        writeSibling(QStringLiteral("s-act.protected"), activeAct);
        writeSibling(QStringLiteral("s-act.waiting-release"), waitingAct);
        writeSibling(QStringLiteral("s-leg.json"), legacyJsonLeg);
        writeSibling(QStringLiteral("s-leg.waiting-release"), waitingLeg);

        QList<EndOutbox::Entry> entries = outbox.entriesForAccount(QStringLiteral("acct-1"));
        QCOMPARE(entries.size(), 3);
        const auto find = [](const QList<EndOutbox::Entry>& list, const QString& sessionId) {
            for (const EndOutbox::Entry& entry : list) {
                if (entry.sessionId == sessionId) {
                    return entry;
                }
            }
            return EndOutbox::Entry();
        };

        // WaitingRelease outranks both Protected and Legacy.
        const EndOutbox::Entry mix = find(entries, QStringLiteral("s-mix"));
        QCOMPARE(mix.delivery, EndDelivery::WaitingRelease);
        QCOMPARE(mix.path, QDir(dir.path()).filePath(QStringLiteral("s-mix.waiting-release")));
        QCOMPARE(mix.supersededPaths.size(), 2);
        QCOMPARE(mix.supersededFingerprints.size(), 2);
        QVERIFY(mix.supersededPaths.contains(QDir(dir.path()).filePath(QStringLiteral("s-mix.json"))));
        QVERIFY(mix.supersededPaths.contains(
            QDir(dir.path()).filePath(QStringLiteral("s-mix.protected"))));
        QVERIFY(outbox.removeIfMatches(mix));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-mix.waiting-release"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-mix.protected"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-mix.json"))));

        // Active outranks WaitingRelease.
        const EndOutbox::Entry act = find(entries, QStringLiteral("s-act"));
        QCOMPARE(act.delivery, EndDelivery::Active);
        QVERIFY(act.report.activeTerms);
        QCOMPARE(act.supersededPaths.size(), 1);
        QVERIFY(act.supersededPaths.contains(
            QDir(dir.path()).filePath(QStringLiteral("s-act.waiting-release"))));
        QVERIFY(outbox.removeIfMatches(act));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-act.protected"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-act.waiting-release"))));

        // WaitingRelease outranks Legacy.
        const EndOutbox::Entry leg = find(entries, QStringLiteral("s-leg"));
        QCOMPARE(leg.delivery, EndDelivery::WaitingRelease);
        QCOMPARE(leg.supersededPaths.size(), 1);
        QVERIFY(outbox.removeIfMatches(leg));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-leg.waiting-release"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-leg.json"))));

        // A replaced winner is never retired (fingerprint fence), and its siblings stay.
        const QByteArray protectedRep = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-rep\",\"failed\":false,"
            "\"delivery\":\"protected\",\"report\":{\"customer_quit\":true,\"hold\":true}}");
        const QByteArray waitingRep = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-rep\",\"failed\":false,"
            "\"delivery\":\"waiting_release\",\"report\":{\"customer_quit\":true,\"hold\":true}}");
        writeSibling(QStringLiteral("s-rep.protected"), protectedRep);
        writeSibling(QStringLiteral("s-rep.waiting-release"), waitingRep);
        entries = outbox.entriesForAccount(QStringLiteral("acct-1"));
        const EndOutbox::Entry first = find(entries, QStringLiteral("s-rep"));
        QCOMPARE(first.delivery, EndDelivery::WaitingRelease);
        const QByteArray newerRep = QByteArrayLiteral(
            "{\"account_id\":\"acct-1\",\"session_id\":\"s-rep\",\"failed\":false,"
            "\"delivery\":\"waiting_release\",\"report\":{\"customer_quit\":true,\"hold\":true,"
            "\"boot_cancel_minimum_disclosed\":true}}");
        writeSibling(QStringLiteral("s-rep.waiting-release"), newerRep);
        QVERIFY(!outbox.removeIfMatches(first));
        QVERIFY(QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-rep.waiting-release"))));
        QVERIFY(QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-rep.protected"))));
        entries = outbox.entriesForAccount(QStringLiteral("acct-1"));
        const EndOutbox::Entry replaced = find(entries, QStringLiteral("s-rep"));
        QVERIFY(outbox.removeIfMatches(replaced));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-rep.waiting-release"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("s-rep.protected"))));
    }

    // 08-27 T1: endSessionWithDelivery(WaitingRelease) posts buildEndRequest to /end (never
    // /end-before-stream and never active_end_confirmed) and stamps the route on its result.
    void waitingReleasePostsTheEndRouteWithTheHoldBody()
    {
        const QString sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");
        QJsonObject session;
        session.insert(QStringLiteral("id"), sessionId);
        session.insert(QStringLiteral("state"), QStringLiteral("ENDING"));
        const QByteArray endingBody = QJsonDocument(session).toJson(QJsonDocument::Compact);

        EndReport boot;
        boot.customerQuit = true;
        boot.hasHold = true;
        boot.hold = true;
        boot.holdMinutes = -1;
        boot.bootCancelMinimumDisclosed = true;

        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->status = 202;
        fake->body = endingBody;

        ControlPlaneResult captured;
        bool called = false;
        client.endSessionWithDelivery(sessionId, false, boot, EndDelivery::WaitingRelease,
                                      [&](const ControlPlaneResult& result) {
                                          captured = result;
                                          called = true;
                                      });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/") + sessionId
                                     + QStringLiteral("/end"));
        QVERIFY(!fake->paths.contains(QStringLiteral("/api/sessions/") + sessionId
                                      + QStringLiteral("/end-before-stream")));
        QCOMPARE(captured.delivery, EndDelivery::WaitingRelease);
        const QJsonObject wire = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(wire.value(QStringLiteral("hold")).toBool(), true);
        QCOMPARE(wire.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QVERIFY(!wire.contains(QStringLiteral("hold_minutes")));
        QVERIFY(!wire.contains(QStringLiteral("active_end_confirmed")));
        QVERIFY(!wire.contains(QStringLiteral("hold_minimum_disclosed")));
        QCOMPARE(ControlPlaneClient::classifyEndAnswer(sessionId, captured).kind,
                 EndAnswerKind::Accepted);

        // A queue wait is free: the same route with no boot marker, and 200 CANCELLED accepts.
        EndReport queue = boot;
        queue.bootCancelMinimumDisclosed = false;
        fake->paths.clear();
        fake->status = 200;
        session.insert(QStringLiteral("state"), QStringLiteral("CANCELLED"));
        fake->body = QJsonDocument(session).toJson(QJsonDocument::Compact);
        called = false;
        client.endSessionWithDelivery(sessionId, false, queue, EndDelivery::WaitingRelease,
                                      [&](const ControlPlaneResult& result) {
                                          captured = result;
                                          called = true;
                                      });
        QTRY_VERIFY(called);
        QCOMPARE(fake->lastPath, QStringLiteral("/api/sessions/") + sessionId
                                     + QStringLiteral("/end"));
        QVERIFY(!fake->paths.contains(QStringLiteral("/api/sessions/") + sessionId
                                      + QStringLiteral("/end-before-stream")));
        QCOMPARE(captured.delivery, EndDelivery::WaitingRelease);
        const QJsonObject queueWire = QJsonDocument::fromJson(fake->lastBody).object();
        QCOMPARE(queueWire.value(QStringLiteral("hold")).toBool(), true);
        QVERIFY(!queueWire.contains(QStringLiteral("boot_cancel_minimum_disclosed")));
        QVERIFY(!queueWire.contains(QStringLiteral("active_end_confirmed")));
        QCOMPARE(ControlPlaneClient::classifyEndAnswer(sessionId, captured).kind,
                 EndAnswerKind::Accepted);
    }
};

QTEST_MAIN(TstControlPlane)

#include "tst_control_plane.moc"
