#pragma once

// The website the client sends a customer to for what the client does not do itself: signing up,
// resetting a password and topping up (Phase 5 D-03, D-04, D-07). Nothing in the client builds a
// website address by hand; these are the only strings, and `SeatHubClient::websiteUrl()` is the
// only place that joins them.
//
// The values are `docs/spec/client.md` § Website links, which records them from `ADR-0092` (the
// apex, superseding the `ADR-0053` hostname). No address here carries a credential, an
// account identifier or a session token: there is no browser-to-app handoff this milestone (D-08).

#include <QString>
#include <QUrl>
#include <QUrlQuery>

namespace SeatHubWeb {

// ADR-0092: the website's apex.
inline constexpr const char* kOrigin = "https://rentapc.online";

// docs/spec/client.md § Website links.
inline constexpr const char* kTopUpPath = "/topup";
inline constexpr const char* kSignUpPath = "/login?mode=signup";
inline constexpr const char* kResetPasswordPath = "/forgot-password";
inline constexpr const char* kTermsPath = "/terms";
inline constexpr const char* kPrivacyPath = "/privacy";

/// The website's own front door: the origin itself and nothing after it. The profile's `Open the
/// website` link opens this (owner answer OD-11, `client.md` § Website links); it promises nothing,
/// because the website has no page for changing account details yet.
inline QUrl homeUrl()
{
    return QUrl(QString::fromLatin1(kOrigin));
}

// The plain activation chat: where a waiting account's `Contact support` goes when the server's own
// address (`GET /api/me/contact`) could not be read or is not an `https://wa.me` one. The app adds
// no message to it there; `supportChatUrl` is the same chat with one.
inline constexpr const char* kActivationChatUrl = "https://wa.me/962789688634";

inline QUrl activationChatUrl()
{
    return QUrl(QString::fromLatin1(kActivationChatUrl));
}

/// 06-07: the same chat with the message already written.
inline QUrl supportChatUrl(const QString& message)
{
    QUrl chat = activationChatUrl();
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("text"), message);
    chat.setQuery(query);
    return chat;
}

/// The full address for one of the paths above. An unknown path yields an empty URL, so a
/// typo cannot send a customer somewhere unintended.
inline QUrl url(const char* path)
{
    const QString p = QString::fromLatin1(path);
    if (p != QLatin1String(kTopUpPath) && p != QLatin1String(kSignUpPath)
        && p != QLatin1String(kResetPasswordPath) && p != QLatin1String(kTermsPath)
        && p != QLatin1String(kPrivacyPath)) {
        return QUrl();
    }
    return QUrl(QString::fromLatin1(kOrigin) + p);
}

} // namespace SeatHubWeb
