#include "vkclient.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrlQuery>

#include "playbacklog.h"

// Р Р°Р·РјРµСЂ РѕРґРЅРѕР№ СЃС‚СЂР°РЅРёС†С‹ РІС‹РґР°С‡Рё VK. audio.search РїСЂРёРЅРёРјР°РµС‚ РґРѕ 300, РЅРѕ 100
// РґР°С‘С‚ СЂР°Р·СѓРјРЅС‹Р№ Р±Р°Р»Р°РЅСЃ РјРµР¶РґСѓ СЃРєРѕСЂРѕСЃС‚СЊСЋ РѕС‚РІРµС‚Р° Рё РѕР±СЉС‘РјРѕРј С‚СЂР°С„РёРєР° РЅР° Android.
static const int kSearchPageSize = 100;
static const QString kAccessTokenSettingKey = QStringLiteral("vk/accessToken");
static const QString kCookiePSettingKey = QStringLiteral("vk/cookieP");
static const QString kCookieRemixsidSettingKey = QStringLiteral("vk/cookieRemixsid");
static const QString kWebTokenSettingKey = QStringLiteral("vk/webToken");
static const QString kWebTokenExpiresSettingKey = QStringLiteral("vk/webTokenExpires");

// VK РѕС‚РґР°С‘С‚ РјРµС‚РѕРґС‹ РјСѓР·С‹РєРё С‚РѕР»СЊРєРѕ web-РєР»РёРµРЅС‚Сѓ. РўРѕРєРµРЅ РґР»СЏ РЅРµРіРѕ РїРѕР»СѓС‡Р°РµС‚СЃСЏ
// РѕР±РјРµРЅРѕРј cookies p + remixsid РЅР° login.vk.ru; Р·Р°РїСЂРѕСЃС‹ РёРґСѓС‚ СЃ Р±СЂР°СѓР·РµСЂРЅС‹Рј
// User-Agent, РёРЅР°С‡Рµ VK СЃС‡РёС‚Р°РµС‚ РєР»РёРµРЅС‚Р° РЅРµРёР·РІРµСЃС‚РЅС‹Рј.
static const char kWebUserAgent[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:153.0) "
    "Gecko/20100101 Firefox/153.0";
static const QString kWebTokenUrl = QStringLiteral("https://login.vk.ru/?act=web_token");
static const QString kWebSearchUrl = QStringLiteral("https://api.vk.ru/method/audio.search");
static const QString kWebClientId = QStringLiteral("6287487");

// РџРѕР»СЊР·РѕРІР°С‚РµР»СЊ РјРѕР¶РµС‚ РІСЃС‚Р°РІРёС‚СЊ РєР°Рє СЃР°Рј С‚РѕРєРµРЅ, С‚Р°Рє Рё СЃРєРѕРїРёСЂРѕРІР°РЅРЅС‹Р№ С„СЂР°РіРјРµРЅС‚
// Р°РґСЂРµСЃРЅРѕР№ СЃС‚СЂРѕРєРё VK РІРёРґР° В«access_token=...&expires_in=0&user_id=...В».
static QString normalizeAccessToken(const QString &raw)
{
    QString token = raw.trimmed();
    if (token.startsWith(QLatin1Char('"')) && token.endsWith(QLatin1Char('"'))
        && token.size() >= 2) {
        token = token.mid(1, token.size() - 2).trimmed();
    }

    // РўРѕРєРµРЅ РјРѕР¶РµС‚ Р±С‹С‚СЊ РІ РЅРѕРІРѕРј С„РѕСЂРјР°С‚Рµ (vk1.a....) РёР»Рё СЃС‚Р°СЂРѕРј (РґР»РёРЅРЅР°СЏ
    // hex-СЃС‚СЂРѕРєР°), РїРѕСЌС‚РѕРјСѓ Р·Р°Р±РёСЂР°РµРј РІСЃС‘ РґРѕ СЂР°Р·РґРµР»РёС‚РµР»СЏ '&' РёР»Рё РїСЂРѕР±РµР»Р°,
    // Р° РЅРµ С‚РѕР»СЊРєРѕ В«Р±РµР·РѕРїР°СЃРЅС‹РµВ» СЃРёРјРІРѕР»С‹.
    const QRegularExpression re(QStringLiteral("access_token=([^&\\s\"']+)"));
    const QRegularExpressionMatch match = re.match(token);
    if (match.hasMatch())
        return match.captured(1);

    // Р•СЃР»Рё РІСЃС‚Р°РІРёР»Рё РіРѕР»С‹Р№ РїР°СЂР°РјРµС‚СЂ Р±РµР· РёРјРµРЅРё (СЂРµРґРєРёР№ СЃР»СѓС‡Р°Р№) вЂ” РЅРµ С‚СЂРѕРіР°РµРј.
    return token;
}

// РџРѕР»СЊР·РѕРІР°С‚РµР»СЊ РјРѕР¶РµС‚ РІСЃС‚Р°РІРёС‚СЊ Р·РЅР°С‡РµРЅРёРµ cookie С†РµР»РёРєРѕРј, С„СЂР°РіРјРµРЅС‚
// В«p=...;В» РёР»Рё СЃС‚СЂРѕРєСѓ В«p=...; remixsid=...В». РћСЃС‚Р°РІР»СЏРµРј С‚РѕР»СЊРєРѕ Р·РЅР°С‡РµРЅРёРµ.
static QString normalizeCookie(const QString &raw, const QString &name)
{
    QString value = raw.trimmed();
    if (value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))
        && value.size() >= 2) {
        value = value.mid(1, value.size() - 2).trimmed();
    }

    // Р•СЃР»Рё РІСЃС‚Р°РІРёР»Рё РІСЃСЋ СЃС‚СЂРѕРєСѓ Cookie: В«remixsid=...; p=...; ...В», Р·Р°Р±РёСЂР°РµРј
    // РёР· РЅРµС‘ РЅСѓР¶РЅСѓСЋ РїР°СЂСѓ, Р° РЅРµ РїРµСЂРІРѕРµ Р·РЅР°С‡РµРЅРёРµ.
    const QStringList parts = value.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString pair = part.trimmed();
        const int equals = pair.indexOf(QLatin1Char('='));
        if (equals <= 0)
            continue;
        if (pair.left(equals).trimmed().compare(name, Qt::CaseInsensitive) == 0)
            return pair.mid(equals + 1).trimmed();
    }

    const QString prefix = name + QLatin1Char('=');
    if (value.startsWith(prefix, Qt::CaseInsensitive))
        value = value.mid(prefix.size());

    const int separator = value.indexOf(QLatin1Char(';'));
    if (separator >= 0)
        value = value.left(separator);

    return value.trimmed();
}

// Web-token РјРѕР¶РЅРѕ РІСЃС‚Р°РІРёС‚СЊ РєР°Рє СЃР°Рј С‚РѕРєРµРЅ, РєР°Рє С„СЂР°РіРјРµРЅС‚
// В«access_token=...&expires_in=...В» РёР»Рё РєР°Рє РІРµСЃСЊ JSON РѕС‚РІРµС‚Р°
// login.vk.ru/?act=web_token СЃ РїРѕР»СЏРјРё access_token Рё expires.
static QString normalizeWebToken(const QString &raw, qint64 *expiresAt)
{
    QString value = raw.trimmed();
    if (value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))
        && value.size() >= 2) {
        value = value.mid(1, value.size() - 2).trimmed();
    }

    const QRegularExpression jsonToken(
        QStringLiteral("\"access_token\"\\s*:\\s*\"([^\"]+)\""));
    const QRegularExpressionMatch jsonMatch = jsonToken.match(value);
    if (jsonMatch.hasMatch()) {
        const QRegularExpression jsonExpires(
            QStringLiteral("\"expires\"\\s*:\\s*(\\d+)"));
        const QRegularExpressionMatch expiresMatch = jsonExpires.match(value);
        if (expiresAt) {
            *expiresAt = expiresMatch.hasMatch()
                             ? expiresMatch.captured(1).toLongLong()
                             : 0;
        }
        return jsonMatch.captured(1).trimmed();
    }

    const QRegularExpression queryToken(
        QStringLiteral("access_token=([^&\\s\"']+)"));
    const QRegularExpressionMatch queryMatch = queryToken.match(value);
    if (queryMatch.hasMatch()) {
        if (expiresAt)
            *expiresAt = 0;
        return queryMatch.captured(1).trimmed();
    }

    if (expiresAt)
        *expiresAt = 0;
    return value;
}

// VK РІС‹РґР°С‘С‚ РґРІР° РІРёРґР° С‚РѕРєРµРЅРѕРІ: Р°РЅРѕРЅРёРјРЅС‹Р№ (РїСЂРµС„РёРєСЃ В«anonym.В») Рё
// РїРѕР»СЊР·РѕРІР°С‚РµР»СЊСЃРєРёР№. РђРЅРѕРЅРёРјРЅС‹Р№ РїРѕР·РІРѕР»СЏРµС‚ Р»РёС€СЊ С‡Р°СЃС‚СЊ РјРµС‚РѕРґРѕРІ (users.get),
// Р° РјСѓР·С‹РєСѓ РёС‰РµС‚ С‚РѕР»СЊРєРѕ РїРѕР»СЊР·РѕРІР°С‚РµР»СЊСЃРєРёР№ web-token.
static bool isAnonymousWebToken(const QString &token)
{
    return token.startsWith(QStringLiteral("anonym."), Qt::CaseInsensitive);
}

// --- РРјРїРѕСЂС‚ web-token РёР· localStorage Р±СЂР°СѓР·РµСЂР° --------------------------
// VK РѕР±РЅРѕРІР»СЏРµС‚ web-token СЃР°Рј, РїРѕРєР° РІ Р±СЂР°СѓР·РµСЂРµ РѕС‚РєСЂС‹С‚Р° Р»СЋР±Р°СЏ СЃС‚СЂР°РЅРёС†Р° vk.ru,
// Рё СЃРєР»Р°РґС‹РІР°РµС‚ РµРіРѕ РІ localStorage. Р§РёС‚Р°С‚СЊ СЌС‚Рѕ С…СЂР°РЅРёР»РёС‰Рµ РїСЂРѕС‰Рµ Рё Р±РµР·РѕРїР°СЃРЅРµРµ,
// С‡РµРј РїРѕРІС‚РѕСЂСЏС‚СЊ cookies: СЃРµСЃСЃРёСЏ Р±СЂР°СѓР·РµСЂР° РЅРµ Р·Р°С‚СЂР°РіРёРІР°РµС‚СЃСЏ, Р° С‚РѕРєРµРЅ РІСЃРµРіРґР°
// СЃРІРµР¶РёР№. РџРѕРґРґРµСЂР¶РёРІР°СЋС‚СЃСЏ Gecko-Р±СЂР°СѓР·РµСЂС‹ (Firefox, Zen, LibreWolf, Waterfox):
// Сѓ РЅРёС… localStorage Р»РµР¶РёС‚ РІ РѕР±С‹С‡РЅРѕРј SQLite-С„Р°Р№Р»Рµ.

struct BrowserTokenCandidate
{
    QString token;
    qint64 expires = 0;
};

static int browserConnectionCounter = 0;

static QStringList geckoProfileRoots()
{
    QStringList roots;
#if defined(Q_OS_WIN)
    const QString appData = qEnvironmentVariable("APPDATA");
    if (!appData.isEmpty()) {
        roots << appData + QStringLiteral("/Mozilla/Firefox/Profiles")
              << appData + QStringLiteral("/zen/Profiles")
              << appData + QStringLiteral("/LibreWolf/Profiles")
              << appData + QStringLiteral("/Waterfox/Profiles")
              << appData + QStringLiteral("/Floorp/Profiles");
    }
#elif defined(Q_OS_MACOS)
    const QString home = QDir::homePath();
    roots << home + QStringLiteral("/Library/Application Support/Firefox/Profiles")
          << home + QStringLiteral("/Library/Application Support/zen/Profiles")
          << home + QStringLiteral("/Library/Application Support/LibreWolf/Profiles")
          << home + QStringLiteral("/Library/Application Support/Waterfox/Profiles");
#else
    const QString home = QDir::homePath();
    roots << home + QStringLiteral("/.mozilla/firefox")
          << home + QStringLiteral("/.zen")
          << home + QStringLiteral("/.librewolf")
          << home + QStringLiteral("/.waterfox")
          << home + QStringLiteral("/.var/app/io.github.zen_browser.zen/.zen")
          << home + QStringLiteral("/.var/app/io.github.zen_browser.zen/.config/zen");
#endif
    return roots;
}

// РљРѕРїРёСЂСѓРµРј Р±Р°Р·Сѓ РІРѕ РІСЂРµРјРµРЅРЅСѓСЋ РїР°РїРєСѓ: Р±СЂР°СѓР·РµСЂ РґРµСЂР¶РёС‚ РµС‘ РѕС‚РєСЂС‹С‚РѕР№, Р° С‡РёС‚Р°С‚СЊ
// С‡СѓР¶РѕР№ С„Р°Р№Р» В«РЅР° Р¶РёРІСѓСЋВ» РЅР° Windows РЅРµР»СЊР·СЏ. Р’РјРµСЃС‚Рµ СЃ Р±Р°Р·РѕР№ РїРµСЂРµРЅРѕСЃРёРј -wal,
// РёРЅР°С‡Рµ РјРѕР¶РЅРѕ РЅРµ СѓРІРёРґРµС‚СЊ РїРѕСЃР»РµРґРЅРёРµ Р·Р°РїРёСЃРё.
static void collectBrowserTokens(const QString &databasePath,
                                 QVector<BrowserTokenCandidate> &tokens)
{
    if (databasePath.isEmpty() || !QFile::exists(databasePath))
        return;

    QTemporaryDir tempDir;
    if (!tempDir.isValid())
        return;
    const QString copyPath = tempDir.filePath(QStringLiteral("ls-data.sqlite"));
    if (!QFile::copy(databasePath, copyPath))
        return;
    for (const char *suffix : {"-wal", "-shm"}) {
        const QString sidePath = databasePath + QLatin1String(suffix);
        if (QFile::exists(sidePath))
            QFile::copy(sidePath, copyPath + QLatin1String(suffix));
    }

    const QString connection = QStringLiteral("vk-browser-%1")
                                   .arg(++browserConnectionCounter);
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(
            QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(copyPath);
        database.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (database.open()) {
            QSqlQuery query(database);
            query.setForwardOnly(true);
            // РљР»СЋС‡ РІРєР»СЋС‡Р°РµС‚ id web-РїСЂРёР»РѕР¶РµРЅРёСЏ: РІ С‚РѕРј Р¶Рµ РїСЂРѕС„РёР»Рµ РјРѕРіСѓС‚ Р»РµР¶Р°С‚СЊ
            // С‚РѕРєРµРЅС‹ РґСЂСѓРіРёС… VK-РїСЂРёР»РѕР¶РµРЅРёР№ (id., dev.), РѕРЅРё РґР»СЏ РјСѓР·С‹РєРё РЅРµ РіРѕРґСЏС‚СЃСЏ.
            query.prepare(QStringLiteral(
                "SELECT value FROM data WHERE key = ?"));
            query.addBindValue(kWebClientId
                               + QStringLiteral(":web_token:login:auth"));
            if (query.exec()) {
                while (query.next()) {
                    const QJsonDocument document = QJsonDocument::fromJson(
                        query.value(0).toString().toUtf8());
                    if (!document.isObject())
                        continue;
                    const QJsonObject object = document.object();
                    const QString token = object.value(QStringLiteral("access_token"))
                                              .toString().trimmed();
                    if (token.isEmpty() || isAnonymousWebToken(token))
                        continue;
                    BrowserTokenCandidate candidate;
                    candidate.token = token;
                    candidate.expires = object.value(QStringLiteral("expires"))
                                            .toVariant().toLongLong();
                    tokens.append(candidate);
                }
            }
            database.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
}

VkClient::VkClient(QObject *parent)
    : QObject(parent)
{
#ifdef Q_OS_ANDROID
    s_vkClientInstance = this;
#endif
#ifdef Q_OS_ANDROID
    s_vkClientInstance = this;
#endif
    QSettings settings;
    const QString saved = normalizeAccessToken(
        settings.value(kAccessTokenSettingKey).toString());
    const QString fromEnvironment = normalizeAccessToken(
        qEnvironmentVariable("VK_ACCESS_TOKEN"));
    m_accessToken = fromEnvironment.isEmpty() ? saved : fromEnvironment;

    const QString savedP = normalizeCookie(
        settings.value(kCookiePSettingKey).toString(), QStringLiteral("p"));
    const QString savedRemixsid = normalizeCookie(
        settings.value(kCookieRemixsidSettingKey).toString(),
        QStringLiteral("remixsid"));
    const QString envP = normalizeCookie(
        qEnvironmentVariable("VK_COOKIE_P"), QStringLiteral("p"));
    const QString envRemixsid = normalizeCookie(
        qEnvironmentVariable("VK_COOKIE_REMIXSID"), QStringLiteral("remixsid"));
    m_webCookieP = envP.isEmpty() ? savedP : envP;
    m_webCookieRemixsid = envRemixsid.isEmpty() ? savedRemixsid : envRemixsid;

    qint64 savedExpires = 0;
    const QString savedWebToken = normalizeWebToken(
        settings.value(kWebTokenSettingKey).toString(), &savedExpires);
    if (!savedWebToken.isEmpty()) {
        savedExpires = settings.value(kWebTokenExpiresSettingKey, savedExpires)
                           .toLongLong();
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        // РџСЂРѕСЃСЂРѕС‡РµРЅРЅС‹Р№ С‚РѕРєРµРЅ РЅРµ Р·Р°РіСЂСѓР¶Р°РµРј: РїСѓСЃС‚СЊ РїРѕР»СЊР·РѕРІР°С‚РµР»СЊ РІСЃС‚Р°РІРёС‚ РЅРѕРІС‹Р№.
        if (savedExpires > 0 && savedExpires <= now) {
            settings.remove(kWebTokenSettingKey);
            settings.remove(kWebTokenExpiresSettingKey);
        } else {
            m_webToken = savedWebToken;
            m_webTokenExpiresAt = savedExpires;
        }
    }

    const QString envWebToken = normalizeWebToken(
        qEnvironmentVariable("VK_WEB_TOKEN"), &savedExpires);
    if (!envWebToken.isEmpty()) {
        m_webToken = envWebToken;
        m_webTokenExpiresAt = savedExpires;
    }

    // Р•СЃР»Рё СЃРѕС…СЂР°РЅС‘РЅРЅРѕРіРѕ С‚РѕРєРµРЅР° РЅРµС‚ РёР»Рё РѕРЅ РІРѕС‚-РІРѕС‚ РёСЃС‚РµС‡С‘С‚, СЃСЂР°Р·Сѓ РїСЂРѕР±СѓРµРј
    // РІР·СЏС‚СЊ СЃРІРµР¶РёР№ РёР· localStorage Р±СЂР°СѓР·РµСЂР°: С‚РѕРіРґР° РїРѕРёСЃРє СЂР°Р±РѕС‚Р°РµС‚ Р±РµР·
    // СЂСѓС‡РЅРѕРіРѕ РєРѕРїРёСЂРѕРІР°РЅРёСЏ С‚РѕРєРµРЅР°.
    if (!webTokenValid())
        importBrowserToken();

    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

VkClient::~VkClient()
{
#ifdef Q_OS_ANDROID
    if (s_vkClientInstance == this)
        s_vkClientInstance = nullptr;
#endif
}
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QPointer>
#include <jni.h>

namespace {
VkClient *s_vkClientInstance = nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_org_somesic_SomeSicActivity_nativeOnVkTokenReceived(JNIEnv *, jclass, jstring token)
{
    const QString value = QJniObject::fromLocalRef(token).toString();
    VkClient *client = s_vkClientInstance;
    if (!client)
        return;
    QPointer<VkClient> guard(client);
    QMetaObject::invokeMethod(client, [guard, value]() {
        if (guard)
            guard->handleAndroidLoginResult(value);
    }, Qt::QueuedConnection);
}
#endif

int VkClient::searchResultLimit()
{
    // VK РЅРµ РѕРіСЂР°РЅРёС‡РёРІР°РµС‚ РѕР±С‰РµРµ С‡РёСЃР»Рѕ СЂРµР·СѓР»СЊС‚Р°С‚РѕРІ РїРѕРёСЃРєР°, РїРѕСЌС‚РѕРјСѓ РїСЂРµРґРµР»Р° РЅРµС‚.
    return 0;
}

void VkClient::setAccessToken(const QString &accessToken)
{
    const QString normalized = normalizeAccessToken(accessToken);
    if (m_accessToken == normalized)
        return;

    m_accessToken = normalized;
    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kAccessTokenSettingKey);
    else
        settings.setValue(kAccessTokenSettingKey, normalized);
    emit accessTokenChanged();
}

void VkClient::setWebCookieP(const QString &value)
{
    const QString normalized = normalizeCookie(value, QStringLiteral("p"));
    if (m_webCookieP == normalized)
        return;

    m_webCookieP = normalized;
    m_webToken.clear();
    m_webTokenExpiresAt = 0;

    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kCookiePSettingKey);
    else
        settings.setValue(kCookiePSettingKey, normalized);
    emit webCookiesChanged();
}

void VkClient::setWebCookieRemixsid(const QString &value)
{
    const QString normalized = normalizeCookie(value, QStringLiteral("remixsid"));
    if (m_webCookieRemixsid == normalized)
        return;

    m_webCookieRemixsid = normalized;
    m_webToken.clear();
    m_webTokenExpiresAt = 0;

    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kCookieRemixsidSettingKey);
    else
        settings.setValue(kCookieRemixsidSettingKey, normalized);
    emit webCookiesChanged();
}

void VkClient::setWebToken(const QString &value)
{
    qint64 expires = 0;
    const QString normalized = normalizeWebToken(value, &expires);
    if (m_webToken == normalized && m_webTokenExpiresAt == expires)
        return;

    m_webToken = normalized;
    m_webTokenExpiresAt = expires;

    QSettings settings;
    if (normalized.isEmpty()) {
        settings.remove(kWebTokenSettingKey);
        settings.remove(kWebTokenExpiresSettingKey);
    } else {
        settings.setValue(kWebTokenSettingKey, normalized);
        settings.setValue(kWebTokenExpiresSettingKey, expires);
    }
    emit webTokenChanged();
}

bool VkClient::importBrowserToken()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // РќРµ РїРµСЂРµС‡РёС‚С‹РІР°РµРј РґРёСЃРє РЅР° РєР°Р¶РґС‹Р№ Р·Р°РїСЂРѕСЃ: РѕРґРЅРѕР№ РїРѕРїС‹С‚РєРё РІ 15 СЃРµРєСѓРЅРґ
    // РґРѕСЃС‚Р°С‚РѕС‡РЅРѕ, С‡С‚РѕР±С‹ РїРѕРґС…РІР°С‚РёС‚СЊ С‚РѕРєРµРЅ, РѕР±РЅРѕРІР»С‘РЅРЅС‹Р№ Р±СЂР°СѓР·РµСЂРѕРј.
    if (now - m_lastBrowserTokenAttempt < 15)
        return false;
    m_lastBrowserTokenAttempt = now;

    QVector<BrowserTokenCandidate> candidates;
    const QStringList roots = geckoProfileRoots();
    for (const QString &root : roots) {
        const QDir profilesDir(root);
        if (!profilesDir.exists())
            continue;
        const QStringList profiles = profilesDir.entryList(
            QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &profile : profiles) {
            const QDir storageDir(profilesDir.filePath(
                profile + QStringLiteral("/storage/default")));
            if (!storageDir.exists())
                continue;
            // Р Р°Р·РЅС‹Рµ РІРєР»Р°РґРєРё/РєРѕРЅС‚РµР№РЅРµСЂС‹ С…СЂР°РЅСЏС‚ С‚РѕРєРµРЅС‹ РІ РѕС‚РґРµР»СЊРЅС‹С… origin-РїР°РїРєР°С….
            const QStringList origins = storageDir.entryList(
                QStringList{QStringLiteral("https+++vk*")},
                QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QString &origin : origins) {
                collectBrowserTokens(
                    storageDir.filePath(origin + QStringLiteral("/ls/data.sqlite")),
                    candidates);
            }
        }
    }

    BrowserTokenCandidate best;
    for (const BrowserTokenCandidate &candidate : candidates) {
        // РџСЂРѕСЃСЂРѕС‡РµРЅРЅС‹Р№ С‚РѕРєРµРЅ Р±СЂР°СѓР·РµСЂ РѕР±РЅРѕРІРёС‚ РїСЂРё СЃР»РµРґСѓСЋС‰РµРј РѕС‚РєСЂС‹С‚РёРё vk.ru;
        // С‚Р°РєРѕР№ РєР°РЅРґРёРґР°С‚ Р±РµСЃРїРѕР»РµР·РµРЅ.
        if (candidate.expires > 0 && candidate.expires <= now + 60)
            continue;
        if (best.token.isEmpty() || candidate.expires > best.expires)
            best = candidate;
    }

    if (best.token.isEmpty())
        return false;

    // РќРµ РїРµСЂРµР·Р°РїРёСЃС‹РІР°РµРј С‚РѕРєРµРЅ, РєРѕС‚РѕСЂС‹Р№ Р¶РёРІС‘С‚ РЅРµ РјРµРЅСЊС€Рµ РЅР°Р№РґРµРЅРЅРѕРіРѕ.
    if (!m_webToken.isEmpty() && best.expires <= m_webTokenExpiresAt)
        return false;

    QJsonObject stored;
    stored.insert(QStringLiteral("access_token"), best.token);
    stored.insert(QStringLiteral("expires"), best.expires);
    setWebToken(QString::fromUtf8(
        QJsonDocument(stored).toJson(QJsonDocument::Compact)));
    return true;
}

bool VkClient::hasWebCookies() const
{
    // Р”Р»СЏ СЃРµСЃСЃРёРё РґРѕСЃС‚Р°С‚РѕС‡РЅРѕ remixsid; p РЅСѓР¶РµРЅ РЅРµ РІРѕ РІСЃРµС… Р°РєРєР°СѓРЅС‚Р°С… Рё
    // РґРѕР±Р°РІР»СЏРµС‚СЃСЏ РІ Cookie, С‚РѕР»СЊРєРѕ РµСЃР»Рё РѕРЅ РµСЃС‚СЊ.
    return !m_webCookieRemixsid.isEmpty();
}

bool VkClient::webTokenValid() const
{
    if (m_webToken.isEmpty())
        return false;
    // 0 РѕР·РЅР°С‡Р°РµС‚ В«СЃСЂРѕРє РЅРµРёР·РІРµСЃС‚РµРЅВ» (С‚РѕРєРµРЅ РІСЃС‚Р°РІР»РµРЅ РІСЂСѓС‡РЅСѓСЋ): РїСЂРѕР±СѓРµРј РµРіРѕ,
    // Р° РїСЂРё РѕС€РёР±РєРµ 5 РїРѕРїСЂРѕСЃРёРј РІСЃС‚Р°РІРёС‚СЊ РЅРѕРІС‹Р№.
    if (m_webTokenExpiresAt == 0)
        return true;
    // РћР±РЅРѕРІР»СЏРµРј Р·Р°СЂР°РЅРµРµ, С‡С‚РѕР±С‹ Р·Р°РїСЂРѕСЃ РЅРµ СѓРїР°Р» РЅР° РёСЃС‚РµС‡РµРЅРёРё С‚РѕРєРµРЅР°.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    return m_webTokenExpiresAt - now > 600;
}

void VkClient::search(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        clearSearch();
        return;
    }

    // РќРѕРІС‹Р№ Р·Р°РїСЂРѕСЃ РѕС‚РјРµРЅСЏРµС‚ РїСЂРµРґС‹РґСѓС‰РёР№: РѕС‚РІРµС‚С‹ СЃС‚Р°СЂРѕР№ РіРµРЅРµСЂР°С†РёРё РёРіРЅРѕСЂРёСЂСѓСЋС‚СЃСЏ.
    ++m_searchGeneration;
    const quint64 generation = m_searchGeneration;
    m_searchAuthRetried = false;

    setSearchError({});
    m_searchKeys.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
    m_searchQuery = trimmed;
    m_searchOffset = 0;
    setHasMoreResults(false);
    setLoadingMore(false);
    setTotalResults(0);
    setSearching(true);

    if (m_accessToken.isEmpty() && !hasWebCookies() && m_webToken.isEmpty()
        && !importBrowserToken()) {
        setSearching(false);
        setSearchError(tr("РЈРєР°Р¶РёС‚Рµ web-token РІ РЅР°СЃС‚СЂРѕР№РєР°С… Vk РёР»Рё РѕС‚РєСЂРѕР№С‚Рµ "
                          "vk.ru РІ Firefox/Zen вЂ” РїСЂРёР»РѕР¶РµРЅРёРµ СЃР°РјРѕ РІРѕР·СЊРјС‘С‚ "
                          "С‚РѕРєРµРЅ РёР· Р±СЂР°СѓР·РµСЂР°."));
        return;
    }

    fetchSearchPage(generation, /*firstPage=*/true);
}

void VkClient::loadMoreSearchResults()
{
    if (m_searchQuery.isEmpty() || !m_searchHasMore || m_searching || m_searchLoadingMore)
        return;

    setLoadingMore(true);
    fetchSearchPage(m_searchGeneration, /*firstPage=*/false);
}

void VkClient::fetchSearchPage(quint64 generation, bool firstPage)
{
    setSearchError({});

    // РЎР°РјС‹Р№ Р±С‹СЃС‚СЂС‹Р№ РїСѓС‚СЊ вЂ” СЃРІРµР¶РёР№ web-token РёР· localStorage Р±СЂР°СѓР·РµСЂР°: РѕРЅ
    // РѕР±РЅРѕРІР»СЏРµС‚СЃСЏ СЃР°Рј, РїРѕРєР° РѕС‚РєСЂС‹С‚Р° Р»СЋР±Р°СЏ СЃС‚СЂР°РЅРёС†Р° vk.ru.
    if (!webTokenValid())
        importBrowserToken();

    if (webTokenValid()) {
        sendSearchRequest(generation, firstPage);
        return;
    }

    // Р•СЃР»Рё РµСЃС‚СЊ cookies, РѕР±РјРµРЅРёРІР°РµРј РёС… РЅР° web-token: РѕР±С‹С‡РЅС‹Р№ OAuth-С‚РѕРєРµРЅ VK
    // Р±РѕР»СЊС€Рµ РЅРµ РїСѓСЃРєР°РµС‚ РІ РјРµС‚РѕРґС‹ РјСѓР·С‹РєРё (РѕС€РёР±РєР° 3 В«Unknown methodВ»).
    if (hasWebCookies()) {
        requestWebToken(generation, firstPage, /*comFallback=*/false);
        return;
    }

    sendSearchRequest(generation, firstPage);
}

void VkClient::requestWebToken(quint64 generation, bool firstPage, bool comFallback)
{
    // VK РїСЂРёРІСЏР·С‹РІР°РµС‚ web_token Рє РїР°СЂРµ В«С…РѕСЃС‚ + OriginВ»: login.vk.ru РїСЂРёРЅРёРјР°РµС‚
    // С‚РѕР»СЊРєРѕ https://vk.ru, login.vk.com вЂ” С‚РѕР»СЊРєРѕ https://vk.com. Р•СЃР»Рё
    // СЃРµСЃСЃРёСЏ РїРѕР»СЊР·РѕРІР°С‚РµР»СЏ Р¶РёРІС‘С‚ РЅР° vk.com, РїРµСЂРІС‹Р№ РІР°СЂРёР°РЅС‚ РѕС‚РІРµС‚РёС‚
    // unauthorized, Рё РјС‹ Р°РІС‚РѕРјР°С‚РёС‡РµСЃРєРё РїСЂРѕР±СѓРµРј РІС‚РѕСЂРѕР№.
    const QUrl tokenUrl(comFallback ? QStringLiteral("https://login.vk.com/?act=web_token")
                                    : kWebTokenUrl);
    const QByteArray origin = comFallback ? QByteArrayLiteral("https://vk.com")
                                          : QByteArrayLiteral("https://vk.ru");

    QNetworkRequest request{tokenUrl};
    request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kWebUserAgent));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/x-www-form-urlencoded"));
    request.setRawHeader("Origin", origin);
    request.setRawHeader("Referer", origin + '/');
    QString cookie = QStringLiteral("remixsid=%1").arg(m_webCookieRemixsid);
    if (!m_webCookieP.isEmpty())
        cookie.prepend(QStringLiteral("p=%1; ").arg(m_webCookieP));
    request.setRawHeader("Cookie", cookie.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.post(
        request, QByteArrayLiteral("version=1&app_id=6287487"));
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, firstPage, comFallback]() {
                handleWebTokenReply(reply, generation, firstPage, comFallback);
            });
}

void VkClient::handleWebTokenReply(QNetworkReply *reply, quint64 generation,
                                   bool firstPage, bool comFallback)
{
    reply->deleteLater();
    if (generation != m_searchGeneration)
        return;

    auto fail = [this, firstPage](const QString &message) {
        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);
        setSearchError(message);
    };

    if (reply->error() != QNetworkReply::NoError) {
        fail(tr("РќРµ СѓРґР°Р»РѕСЃСЊ РїРѕР»СѓС‡РёС‚СЊ web-token VK: %1")
                 .arg(reply->errorString()));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        fail(tr("РќРµРІРµСЂРЅС‹Р№ РѕС‚РІРµС‚ VK РїСЂРё РїРѕР»СѓС‡РµРЅРёРё web-token"));
        return;
    }

    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("type")).toString() != QStringLiteral("okay")) {
        const QString info = root.value(QStringLiteral("error_info")).toString();
        if (info.compare(QStringLiteral("unauthorized"), Qt::CaseInsensitive) == 0) {
            fail(tr("VK РЅРµ РїСЂРёРЅСЏР» cookies. Р’РѕР№РґРёС‚Рµ РЅР° vk.ru Р·Р°РЅРѕРІРѕ Рё РѕР±РЅРѕРІРёС‚Рµ "
                    "remixsid Р»РёР±Рѕ РІРѕР·СЊРјРёС‚Рµ web-token РёР· localStorage "
                    "(Console РЅР° vk.ru/music)."));
        } else {
            fail(tr("VK РЅРµ РІС‹РґР°Р» web-token: %1")
                     .arg(info.isEmpty() ? tr("РЅРµРёР·РІРµСЃС‚РЅР°СЏ РѕС€РёР±РєР°") : info));
        }
        return;
    }

    const QJsonObject data = root.value(QStringLiteral("data")).toObject();
    const QString token = data.value(QStringLiteral("access_token")).toString().trimmed();
    if (token.isEmpty()) {
        fail(tr("VK РІРµСЂРЅСѓР» РїСѓСЃС‚РѕР№ web-token"));
        return;
    }

    qint64 expires = data.value(QStringLiteral("expires")).toVariant().toLongLong();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // Р’ web_token РїРѕР»Рµ expires вЂ” Р°Р±СЃРѕР»СЋС‚РЅРѕРµ unix-РІСЂРµРјСЏ; РЅР° РІСЃСЏРєРёР№ СЃР»СѓС‡Р°Р№
    // РїРѕРґРґРµСЂР¶РёРІР°РµРј Рё РѕС‚РЅРѕСЃРёС‚РµР»СЊРЅС‹Р№ СЃСЂРѕРє Р¶РёР·РЅРё.
    if (expires < 1000000000LL)
        expires = now + qMax<qint64>(expires, 3600);

    // РЎРѕС…СЂР°РЅСЏРµРј С‚РѕРєРµРЅ РІ РЅР°СЃС‚СЂРѕР№РєР°С…: РёРЅР°С‡Рµ РїРѕР»СѓС‡РµРЅРЅС‹Р№ РїРѕ cookies web-token
    // С‚РµСЂСЏРµС‚СЃСЏ РїСЂРё РїРµСЂРµР·Р°РїСѓСЃРєРµ, Рё РїСЂРёР»РѕР¶РµРЅРёРµ СЃРЅРѕРІР° РІС‹РЅСѓР¶РґРµРЅРѕ РѕР±РјРµРЅРёРІР°С‚СЊ
    // cookies (РёР»Рё РѕСЃС‚Р°С‘С‚СЃСЏ Р±РµР· РґРѕСЃС‚СѓРїР°, РµСЃР»Рё cookies РЅРµ Р·Р°РґР°РЅС‹).
    QJsonObject stored;
    stored.insert(QStringLiteral("access_token"), token);
    stored.insert(QStringLiteral("expires"), expires);
    setWebToken(QString::fromUtf8(
        QJsonDocument(stored).toJson(QJsonDocument::Compact)));

    sendSearchRequest(generation, firstPage);
}

void VkClient::sendSearchRequest(quint64 generation, bool firstPage)
{
    const bool useWebToken = !m_webToken.isEmpty();

    if (useWebToken && isAnonymousWebToken(m_webToken)) {
        // РђРЅРѕРЅРёРјРЅС‹Р№ С‚РѕРєРµРЅ VK РІС‹РґР°С‘С‚ РґР»СЏ РїСѓР±Р»РёС‡РЅС‹С… СЃС‚СЂР°РЅРёС†, РЅРѕ РїРѕРёСЃРє РјСѓР·С‹РєРё
        // СЃ РЅРёРј Р·Р°РєСЂС‹С‚ (РєРѕРґ 28/1114). РќРµ С‚СЂР°С‚РёРј Р·Р°РїСЂРѕСЃ вЂ” РѕР±СЉСЏСЃРЅСЏРµРј, С‡С‚Рѕ РЅСѓР¶РЅРѕ.
        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);
        setSearchError(tr("Р’СЃС‚Р°РІР»РµРЅ Р°РЅРѕРЅРёРјРЅС‹Р№ С‚РѕРєРµРЅ вЂ” VK РЅРµ СЂР°Р·СЂРµС€Р°РµС‚ СЃ РЅРёРј "
                          "РїРѕРёСЃРє РјСѓР·С‹РєРё. РќСѓР¶РµРЅ РїРѕР»СЊР·РѕРІР°С‚РµР»СЊСЃРєРёР№ web-token: "
                          "РЅР° vk.ru/music РѕС‚РєСЂРѕР№С‚Рµ Console Рё РІС‹РїРѕР»РЅРёС‚Рµ "
                          "copy(localStorage['6287487:web_token:login:auth'])."));
        return;
    }

    QNetworkRequest request;
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);
    QNetworkReply *reply = nullptr;

    if (useWebToken) {
        QUrl url(kWebSearchUrl);
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.282"));
        params.addQueryItem(QStringLiteral("access_token"), m_webToken);
        params.addQueryItem(QStringLiteral("client_id"), kWebClientId);
        params.addQueryItem(QStringLiteral("lang"), QStringLiteral("ru"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QString::fromLatin1(kWebUserAgent));
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));

        QUrlQuery form;
        form.addQueryItem(QStringLiteral("q"), m_searchQuery);
        form.addQueryItem(QStringLiteral("count"), QString::number(kSearchPageSize));
        form.addQueryItem(QStringLiteral("offset"), QString::number(m_searchOffset));
        reply = m_network.post(request, form.toString(QUrl::FullyEncoded).toUtf8());
    } else {
        QUrl url(QStringLiteral("https://api.vk.com/method/audio.search"));
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("q"), m_searchQuery);
        params.addQueryItem(QStringLiteral("count"), QString::number(kSearchPageSize));
        params.addQueryItem(QStringLiteral("offset"), QString::number(m_searchOffset));
        params.addQueryItem(QStringLiteral("access_token"), m_accessToken);
        // audio.search СЃС‚Р°Р±РёР»СЊРЅРѕ СЂР°Р±РѕС‚Р°РµС‚ РЅР° РІРµСЂСЃРёРё 5.131.
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.131"));
        params.addQueryItem(QStringLiteral("https"), QStringLiteral("1"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
        reply = m_network.get(request);
    }

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, firstPage]() {
                handleSearchReply(reply, generation, firstPage);
            });
}

void VkClient::handleSearchReply(QNetworkReply *reply, quint64 generation, bool firstPage)
{
    reply->deleteLater();
    if (generation != m_searchGeneration)
        return;

    if (firstPage)
        setSearching(false);
    else
        setLoadingMore(false);

    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401 || status == 403) {
            setSearchError(tr("VK РѕС‚РєР»РѕРЅРёР» РїРѕРёСЃРє (HTTP %1). "
                              "РџСЂРѕРІРµСЂСЊС‚Рµ access token РІ РЅР°СЃС‚СЂРѕР№РєР°С….")
                               .arg(status));
        } else {
            setSearchError(tr("РќРµ СѓРґР°Р»РѕСЃСЊ РІС‹РїРѕР»РЅРёС‚СЊ РїРѕРёСЃРє РІ VK: %1")
                               .arg(reply->errorString()));
        }
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        setSearchError(tr("РќРµРІРµСЂРЅС‹Р№ РѕС‚РІРµС‚ РїРѕРёСЃРєР° РѕС‚ VK"));
        return;
    }

    const QJsonObject root = doc.object();

    // РћС€РёР±РєРё VK API РїСЂРёС…РѕРґСЏС‚ СЃ HTTP 200 РІ РІРёРґРµ {"error": {...}}.
    if (root.contains(QStringLiteral("error"))) {
        const QJsonObject error = root.value(QStringLiteral("error")).toObject();
        const int code = error.value(QStringLiteral("error_code")).toInt();
        const QString message = error.value(QStringLiteral("error_msg")).toString();
        if (code == 5) {
            // Web-token РјРѕРі РёСЃС‚РµС‡СЊ СЂР°РЅСЊС€Рµ СЃСЂРѕРєР°: СѓР±РёСЂР°РµРј РµРіРѕ, С‡С‚РѕР±С‹ РІ
            // СЃР»РµРґСѓСЋС‰РёР№ СЂР°Р· РІР·СЏС‚СЊ СЃРІРµР¶РёР№ РёР· Р±СЂР°СѓР·РµСЂР° РёР»Рё Р·Р°РїСЂРѕСЃРёС‚СЊ РЅРѕРІС‹Р№.
            if (!m_webToken.isEmpty())
                setWebToken(QString());
            m_lastBrowserTokenAttempt = 0;
            // РћРґРЅР° Р°РІС‚РѕРјР°С‚РёС‡РµСЃРєР°СЏ РїРѕРїС‹С‚РєР° РІРѕСЃСЃС‚Р°РЅРѕРІРёС‚СЊ РґРѕСЃС‚СѓРї: СЃРІРµР¶РёР№ С‚РѕРєРµРЅ
            // РёР· Р±СЂР°СѓР·РµСЂР° (VK РѕР±РЅРѕРІР»СЏРµС‚ РµРіРѕ СЃР°Рј) РёР»Рё РѕР±РјРµРЅ cookies РЅР° РЅРѕРІС‹Р№.
            if (!m_searchAuthRetried) {
                m_searchAuthRetried = true;
                if (importBrowserToken() && webTokenValid()) {
                    fetchSearchPage(generation, firstPage);
                    return;
                }
                if (hasWebCookies()) {
                    requestWebToken(generation, firstPage, /*comFallback=*/false);
                    return;
                }
            }
            setSearchError(tr("VK РѕС‚РєР»РѕРЅРёР» С‚РѕРєРµРЅ (web-token РјРѕРі РёСЃС‚РµС‡СЊ). "
                              "РћР±РЅРѕРІРёС‚Рµ СЃС‚СЂР°РЅРёС†Сѓ vk.ru РІ Firefox/Zen Рё "
                              "РїРѕРІС‚РѕСЂРёС‚Рµ РїРѕРёСЃРє вЂ” РїСЂРёР»РѕР¶РµРЅРёРµ РїРѕРґС…РІР°С‚РёС‚ "
                              "СЃРІРµР¶РёР№ С‚РѕРєРµРЅ РёР· Р±СЂР°СѓР·РµСЂР°."));
        } else if (code == 1114 || code == 28) {
            if (isAnonymousWebToken(m_webToken))
                setWebToken(QString());
            setSearchError(tr("Р­С‚Рѕ Р°РЅРѕРЅРёРјРЅС‹Р№ С‚РѕРєРµРЅ вЂ” VK РЅРµ СЂР°Р·СЂРµС€Р°РµС‚ СЃ РЅРёРј "
                              "РїРѕРёСЃРє РјСѓР·С‹РєРё. РќСѓР¶РµРЅ РїРѕР»СЊР·РѕРІР°С‚РµР»СЊСЃРєРёР№ web-token: "
                              "РЅР° vk.ru/music РѕС‚РєСЂРѕР№С‚Рµ Console Рё РІС‹РїРѕР»РЅРёС‚Рµ "
                              "copy(localStorage['6287487:web_token:login:auth'])."));
        } else if (code == 3) {
            setSearchError(tr("VK РѕС‚РєР»СЋС‡РёР» РїРѕРёСЃРє РјСѓР·С‹РєРё РґР»СЏ РѕР±С‹С‡РЅРѕРіРѕ С‚РѕРєРµРЅР°. "
                              "РЈРєР°Р¶РёС‚Рµ РІ РЅР°СЃС‚СЂРѕР№РєР°С… Vk РїРѕР»СЊР·РѕРІР°С‚РµР»СЊСЃРєРёР№ "
                              "web-token СЃ vk.ru."));
        } else if (code == 15) {
            setSearchError(tr("VK РЅРµ РґР°Р» РґРѕСЃС‚СѓРї Рє Р°СѓРґРёРѕ. РџСЂРѕРІРµСЂСЊС‚Рµ, С‡С‚Рѕ cookies "
                              "p Рё remixsid РґРµР№СЃС‚РІСѓСЋС‰РёРµ Рё Р°РєРєР°СѓРЅС‚ Р·Р°Р»РѕРіРёРЅРµРЅ."));
        } else if (message.isEmpty()) {
            setSearchError(tr("РћС€РёР±РєР° VK API (РєРѕРґ %1)").arg(code));
        } else {
            setSearchError(tr("РћС€РёР±РєР° VK API: %1 (РєРѕРґ %2)").arg(message).arg(code));
        }
        return;
    }

    const QJsonValue responseValue = root.value(QStringLiteral("response"));
    const QJsonObject response = responseValue.toObject();
    // РќР° СЃР»СѓС‡Р°Р№ РЅРµСЃС‚Р°РЅРґР°СЂС‚РЅРѕРіРѕ РѕС‚РІРµС‚Р°: items РјРѕР¶РµС‚ Р»РµР¶Р°С‚СЊ РїСЂСЏРјРѕ РІ response.
    const QJsonArray items = response.value(QStringLiteral("items")).toArray();
    const int count = response.value(QStringLiteral("count")).toInt();

    QVector<Song> newSongs;
    newSongs.reserve(items.size());

    for (const QJsonValue &value : items) {
        const QJsonObject track = value.toObject();
        const QString title = track.value(QStringLiteral("title")).toString().trimmed();
        const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
        const QString mediaUrl = track.value(QStringLiteral("url")).toString().trimmed();
        const qint64 id = track.value(QStringLiteral("id"))
                              .toVariant().toLongLong();
        const qint64 ownerId = track.value(QStringLiteral("owner_id"))
                                   .toVariant().toLongLong();

        // РўСЂРµРєРё Р±РµР· РїСЂСЏРјРѕР№ СЃСЃС‹Р»РєРё (РЅРµРґРѕСЃС‚СѓРїРЅС‹ РїРѕ Р»РёС†РµРЅР·РёРё/СЂРµРіРёРѕРЅСѓ) РїСЂРѕРїСѓСЃРєР°РµРј.
        if (title.isEmpty() || mediaUrl.isEmpty())
            continue;

        const QString stableKey =
            id > 0 ? QStringLiteral("vk:%1_%2").arg(ownerId).arg(id)
                   : mediaUrl;
        if (m_searchKeys.contains(stableKey))
            continue;
        m_searchKeys.insert(stableKey);

        Song song;
        song.title = title;
        song.artist = artist.isEmpty() ? QStringLiteral("VK") : artist;
        // VK РѕС‚РґР°С‘С‚ РїСЂСЏРјСѓСЋ MP3-СЃСЃС‹Р»РєСѓ. Р•С‘ СЃСЂРѕРє Р¶РёР·РЅРё РѕРіСЂР°РЅРёС‡РµРЅ, РїРѕСЌС‚РѕРјСѓ
        // РїР»РµРµСЂ Рё Р·Р°РіСЂСѓР·С‡РёРє РїРѕР»СѓС‡Р°СЋС‚ СЃРІРµР¶РёР№ Р°РґСЂРµСЃ СЃСЂР°Р·Сѓ РїРѕСЃР»Рµ РїРѕРёСЃРєР°.
        song.source = mediaUrl;
        song.downloadSource = mediaUrl;
        if (id > 0)
            song.downloadKey = stableKey;
        newSongs.append(song);
    }

    const int requestOffset = m_searchOffset;
    m_searchOffset = requestOffset + items.size();

    if (firstPage) {
        m_searchSongs = newSongs;
        m_searchResults.setSongs(newSongs);
    } else if (!newSongs.isEmpty()) {
        m_searchSongs += newSongs;
        m_searchResults.appendSongs(newSongs);
    }

    setTotalResults(count);
    // Р•СЃР»Рё СЃРµСЂРІРµСЂ РІРµСЂРЅСѓР» РїСѓСЃС‚СѓСЋ СЃС‚СЂР°РЅРёС†Сѓ РёР»Рё СѓР¶Рµ РѕС‚РґР°Р» РІСЃС‘, РґРѕРіСЂСѓР¶Р°С‚СЊ РЅРµС‡РµРіРѕ.
    setHasMoreResults(!items.isEmpty() && count > 0 && m_searchOffset < count);
}

void VkClient::clearSearch()
{
    ++m_searchGeneration;
    setSearching(false);
    setLoadingMore(false);
    setHasMoreResults(false);
    setTotalResults(0);
    setSearchError({});
    m_searchQuery.clear();
    m_searchOffset = 0;
    m_searchKeys.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
    m_pendingFailureSource.clear();
    m_trackUrlRefreshedAt.clear();
}

void VkClient::playSearchResult(int index)
{
    if (index < 0 || index >= m_searchSongs.size())
        return;

    // Р РµР·СѓР»СЊС‚Р°С‚С‹ РїРѕРёСЃРєР° СЃС‚Р°РЅРѕРІСЏС‚СЃСЏ РѕС‡РµСЂРµРґСЊСЋ РІРѕСЃРїСЂРѕРёР·РІРµРґРµРЅРёСЏ, РїРѕРєР°
    // РїРѕР»СЊР·РѕРІР°С‚РµР»СЊ РЅРµ РІРµСЂРЅС‘С‚СЃСЏ Рє Р»РѕРєР°Р»СЊРЅРѕР№ Р±РёР±Р»РёРѕС‚РµРєРµ.
    setActive(true);
    m_pendingFailureSource.clear();
    emit searchPlaybackRequested(m_searchSongs, index);
}

int VkClient::indexOfSearchSource(const QString &source) const
{
    if (source.isEmpty())
        return -1;
    for (int i = 0; i < m_searchSongs.size(); ++i) {
        if (m_searchSongs.at(i).source == source)
            return i;
    }
    return -1;
}

QString VkClient::audiosKeyForSource(const QString &source) const
{
    const int index = indexOfSearchSource(source);
    if (index < 0)
        return {};

    const QString key = m_searchSongs.at(index).downloadKey;
    if (!key.startsWith(QStringLiteral("vk:")))
        return {};

    // downloadKey РёРјРµРµС‚ РІРёРґ В«vk:<owner_id>_<audio_id>В» вЂ” СЂРѕРІРЅРѕ С‚Рѕ, С‡С‚Рѕ
    // РїСЂРёРЅРёРјР°РµС‚ РїР°СЂР°РјРµС‚СЂ audios Сѓ audio.getById.
    const QString ids = key.mid(3);
    const QStringList parts = ids.split(QLatin1Char('_'));
    if (parts.size() != 2 || parts.at(0).isEmpty() || parts.at(1).isEmpty())
        return {};
    return ids;
}

void VkClient::refreshTrackUrl(const QString &source)
{
    const QString audios = audiosKeyForSource(source);
    if (audios.isEmpty()) {
        logPlaybackIssue(QStringLiteral("vk refresh: no track id for source %1")
                                 .arg(source));
        return;
    }

    // РќРµ С‡Р°С‰Рµ РѕРґРЅРѕР№ РїРѕРїС‹С‚РєРё РІ РјРёРЅСѓС‚Сѓ РЅР° С‚СЂРµРє. РљР»СЋС‡ вЂ” СЃС‚Р°Р±РёР»СЊРЅС‹Р№ id С‚СЂРµРєР°,
    // Р° РЅРµ СЃСЃС‹Р»РєР°: РєР°Р¶РґР°СЏ РїРѕРїС‹С‚РєР° РїСЂРёРЅРѕСЃРёС‚ РЅРѕРІСѓСЋ РїРѕРґРїРёСЃР°РЅРЅСѓСЋ СЃСЃС‹Р»РєСѓ, Рё
    // РїСЂРёРІСЏР·РєР° Рє Р°РґСЂРµСЃСѓ РїРѕР·РІРѕР»РёР»Р° Р±С‹ РїРѕРІС‚РѕСЂСЏС‚СЊ Р·Р°РїСЂРѕСЃ Р±РµСЃРєРѕРЅРµС‡РЅРѕ, РµСЃР»Рё
    // С‚СЂРµРє РЅРµ РѕС‚РєСЂС‹РІР°РµС‚СЃСЏ РїРѕ РґСЂСѓРіРѕР№ РїСЂРёС‡РёРЅРµ.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const auto previous = m_trackUrlRefreshedAt.constFind(audios);
    if (previous != m_trackUrlRefreshedAt.constEnd()
        && now - previous.value() < 60) {
        logPlaybackIssue(QStringLiteral("vk refresh: throttled for %1").arg(audios));
        return;
    }
    m_trackUrlRefreshedAt.insert(audios, now);
    m_pendingFailureSource = source;

    logPlaybackIssue(QStringLiteral("vk refresh: requested %1").arg(audios));
    requestTrackUrl(source, /*retriedAfterAuth=*/false);
}

void VkClient::requestTrackUrl(const QString &source, bool retriedAfterAuth)
{
    const QString audios = audiosKeyForSource(source);
    if (audios.isEmpty())
        return;

    bool haveWebToken = webTokenValid();
    if (!haveWebToken)
        haveWebToken = importBrowserToken() && webTokenValid();

    if (!haveWebToken) {
        // РџСЂРёС‡РёРЅР°, РїРѕ РєРѕС‚РѕСЂРѕР№ РїСЂРёС€Р»РѕСЃСЊ РёРґС‚Рё С‡РµСЂРµР· access_token: РѕР±С‹С‡РЅРѕ СЌС‚Рѕ
        // РёСЃС‚С‘РєС€РёР№ web-С‚РѕРєРµРЅ (РµРіРѕ РѕР±РЅРѕРІР»СЏРµС‚ С‚РѕР»СЊРєРѕ Р±СЂР°СѓР·РµСЂ РЅР° vk.ru).
        logPlaybackIssue(
                QStringLiteral("vk refresh: web token unavailable (%1), "
                               "using access token")
                        .arg(m_webToken.isEmpty()
                                     ? QStringLiteral("none")
                                     : QStringLiteral("expired at %1")
                                               .arg(m_webTokenExpiresAt)));
    }

    if (!haveWebToken && m_accessToken.isEmpty()) {
        qWarning() << "SomeSic: cannot refresh VK track URL: no token";
        logPlaybackIssue(QStringLiteral("vk refresh: no token"));
        return;
    }

    QNetworkRequest request;
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = nullptr;
    if (haveWebToken) {
        QUrl url(QStringLiteral("https://api.vk.ru/method/audio.getById"));
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.282"));
        params.addQueryItem(QStringLiteral("access_token"), m_webToken);
        params.addQueryItem(QStringLiteral("client_id"), kWebClientId);
        params.addQueryItem(QStringLiteral("lang"), QStringLiteral("ru"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QString::fromLatin1(kWebUserAgent));
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));

        QUrlQuery form;
        form.addQueryItem(QStringLiteral("audios"), audios);
        reply = m_network.post(request,
                               form.toString(QUrl::FullyEncoded).toUtf8());
    } else {
        QUrl url(QStringLiteral("https://api.vk.com/method/audio.getById"));
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("audios"), audios);
        params.addQueryItem(QStringLiteral("access_token"), m_accessToken);
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.131"));
        params.addQueryItem(QStringLiteral("https"), QStringLiteral("1"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QStringLiteral("SomeSic/0.1"));
        reply = m_network.get(request);
    }

    if (!reply)
        return;
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, source, retriedAfterAuth]() {
                handleTrackUrlReply(reply, source, retriedAfterAuth);
            });
}

void VkClient::handleTrackUrlReply(QNetworkReply *reply, const QString &source,
                                   bool retriedAfterAuth)
{
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
        qWarning() << "SomeSic: VK audio.getById failed:" << reply->errorString();
        logPlaybackIssue(QStringLiteral("vk refresh: request failed: %1")
                                 .arg(reply->errorString()));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        logPlaybackIssue(QStringLiteral("vk refresh: unparsable response: %1")
                                 .arg(parseError.errorString()));
        return;
    }

    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("error"))) {
        const QJsonObject error = root.value(QStringLiteral("error")).toObject();
        const int code = error.value(QStringLiteral("error_code")).toInt();
        qWarning() << "SomeSic: VK audio.getById error" << code
                   << error.value(QStringLiteral("error_msg")).toString();
        logPlaybackIssue(
                QStringLiteral("vk refresh: api error %1: %2")
                        .arg(code)
                        .arg(error.value(QStringLiteral("error_msg")).toString()));
        if (code == 5 && !retriedAfterAuth) {
            // РўРѕРєРµРЅ РјРѕРі РёСЃС‚РµС‡СЊ: РїСЂРѕР±СѓРµРј РѕРґРёРЅ СЂР°Р· РІР·СЏС‚СЊ СЃРІРµР¶РёР№ Рё РїРѕРІС‚РѕСЂРёС‚СЊ.
            if (!m_webToken.isEmpty())
                setWebToken(QString());
            m_lastBrowserTokenAttempt = 0;
            const bool imported = importBrowserToken() && webTokenValid();
            logPlaybackIssue(
                    QStringLiteral("vk refresh: fresh token %1")
                            .arg(imported ? QStringLiteral("imported, retrying")
                                          : QStringLiteral("is not available; "
                                                           "open vk.ru in the browser "
                                                           "or update the token")));
            if (imported)
                requestTrackUrl(source, /*retriedAfterAuth=*/true);
        }
        return;
    }

    const QJsonArray response = root.value(QStringLiteral("response")).toArray();
    if (response.isEmpty()) {
        logPlaybackIssue(QStringLiteral("vk refresh: empty response"));
        return;
    }

    const QString url = response.first().toObject()
                            .value(QStringLiteral("url")).toString().trimmed();
    if (url.isEmpty()) {
        logPlaybackIssue(QStringLiteral("vk refresh: response has no url"));
        return;
    }

    const int index = indexOfSearchSource(source);
    if (index < 0) {
        logPlaybackIssue(QStringLiteral("vk refresh: track is no longer in search results"));
        return;
    }

    Song song = m_searchSongs.at(index);
    song.source = url;
    song.downloadSource = url;
    m_searchSongs[index] = song;
    m_searchResults.replaceSource(source, song);

    // РџРѕРІС‚РѕСЂРЅРѕ Р·Р°РїСѓСЃРєР°РµРј С‚СЂРµРє С‚РѕР»СЊРєРѕ РµСЃР»Рё РїРѕР»СЊР·РѕРІР°С‚РµР»СЊ РІСЃС‘ РµС‰С‘ СЃР»СѓС€Р°РµС‚
    // РёРјРµРЅРЅРѕ РµРіРѕ: Р·Р° РІСЂРµРјСЏ Р·Р°РїСЂРѕСЃР° РѕРЅ РјРѕРі РІС‹Р±СЂР°С‚СЊ РґСЂСѓРіРѕР№.
    const bool restart = source == m_pendingFailureSource && m_active;
    logPlaybackIssue(QStringLiteral("vk refresh: got new url (%1), active=%2 restart=%3")
                             .arg(QUrl(url).host())
                             .arg(m_active ? 1 : 0)
                             .arg(restart ? 1 : 0));
    if (restart) {
        m_pendingFailureSource.clear();
        emit searchPlaybackRequested(m_searchSongs, index);
    }
}

bool VkClient::loginSupported() const
{
#ifdef Q_OS_ANDROID
    return true;
#else
    return false;
#endif
}

void VkClient::setLoginInProgress(bool value)
{
    if (m_loginInProgress == value)
        return;
    m_loginInProgress = value;
    emit loginInProgressChanged();
}

void VkClient::loginInBrowser()
{
#ifdef Q_OS_ANDROID
    if (m_loginInProgress)
        return;
    setSearchError({});
    const jboolean started = QJniObject::callStaticMethod<jboolean>(
        "org/somesic/SomeSicActivity", "startVkLogin", "()Z");
    if (!started) {
        setSearchError(tr("Не удалось открыть экран входа VK."));
        return;
    }
    setLoginInProgress(true);
#else
    setSearchError(tr("Вход через браузер в приложении поддерживается на Android. "
                      "На ПК используйте импорт web-token из браузера или вставьте token/cookies вручную."));
#endif
}

#ifdef Q_OS_ANDROID
void VkClient::handleAndroidLoginResult(const QString &token)
{
    setLoginInProgress(false);
    const QString trimmed = token.trimmed();
    if (trimmed.isEmpty()) {
        setSearchError(tr("Вход в VK не завершён: токен не получен. "
                          "Войдите в аккаунт и откройте раздел музыки, затем повторите."));
        return;
    }

    // JS возвращает JSON из localStorage: {"access_token":...,"expires":...}.
    // setWebToken() умеет нормализовать этот формат.
    setWebToken(trimmed);
    if (m_webToken.isEmpty() || isAnonymousWebToken(m_webToken)) {
        setSearchError(tr("Получен пустой или анонимный web-token. "
                          "Убедитесь, что вы вошли в свой аккаунт VK и открыли аудио."));
        return;
    }
    setSearchError({});
}
#endif
void VkClient::deactivate()
{
    if (!m_active)
        return;
    setActive(false);
}

void VkClient::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged(active);
}

void VkClient::setSearching(bool searching)
{
    if (m_searching == searching)
        return;
    m_searching = searching;
    emit searchingChanged();
}

void VkClient::setSearchError(const QString &message)
{
    if (m_searchError == message)
        return;
    m_searchError = message;
    emit searchErrorChanged();
}

void VkClient::setLoadingMore(bool loading)
{
    if (m_searchLoadingMore == loading)
        return;
    m_searchLoadingMore = loading;
    emit loadingMoreChanged();
}

void VkClient::setHasMoreResults(bool hasMore)
{
    if (m_searchHasMore == hasMore)
        return;
    m_searchHasMore = hasMore;
    emit hasMoreResultsChanged();
}

void VkClient::setTotalResults(int total)
{
    if (m_searchTotal == total)
        return;
    m_searchTotal = total;
    emit totalResultsChanged();
}


