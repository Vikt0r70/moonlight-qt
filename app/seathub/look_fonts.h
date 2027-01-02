#pragma once

#include <QFontDatabase>
#include <QObject>
#include <QString>

// The look's three type families (the font files themselves are fetched at build time by
// scripts/fetch-fonts.ps1 and never stored in this repository).
namespace LookFonts {

// Loads the six font files from `folder` and writes the family names Qt gives them into the
// `Look` singleton. A family whose file does not load keeps the fallback Look.qml names.
inline void apply(QObject* look, const QString& folder)
{
    if (!look) {
        return;
    }

    const auto load = [&folder](const char* file) {
        const int id = QFontDatabase::addApplicationFont(folder + QLatin1Char('/') + QLatin1String(file));
        return id < 0 ? QString() : QFontDatabase::applicationFontFamilies(id).value(0);
    };
    const auto set = [look](const char* property, const QString& family) {
        if (!family.isEmpty()) {
            look->setProperty(property, family);
        }
    };

    set("titleFamily", load("CabinetGrotesk-Extrabold.otf"));
    set("textFamily", load("Satoshi-Regular.otf"));
    load("Satoshi-Medium.otf");
    load("Satoshi-Bold.otf");
    set("monoFamily", load("GeistMono-Regular.ttf"));
    load("GeistMono-Medium.ttf");
}

}  // namespace LookFonts
