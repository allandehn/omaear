#include "feed.h"

#include <QDateTime>
#include <QUrl>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>

namespace {
struct HtmlEntity {
    const char *name;
    char16_t code;
};

// Standard HTML 4.01 named entities plus XML's &apos;, strictly sorted by ASCII name.
// nbsp maps to regular space (0x0020) so descriptions wrap naturally.
constexpr HtmlEntity kHtmlEntities[] = {
    {"AElig", 0x00C6}, {"Aacute", 0x00C1}, {"Acirc", 0x00C2}, {"Agrave", 0x00C0},
    {"Alpha", 0x0391}, {"Aring", 0x00C5}, {"Atilde", 0x00C3}, {"Auml", 0x00C4},
    {"Beta", 0x0392}, {"Ccedil", 0x00C7}, {"Chi", 0x03A7}, {"Dagger", 0x2021},
    {"Delta", 0x0394}, {"ETH", 0x00D0}, {"Eacute", 0x00C9}, {"Ecirc", 0x00CA},
    {"Egrave", 0x00C8}, {"Epsilon", 0x0395}, {"Eta", 0x0397}, {"Euml", 0x00CB},
    {"Gamma", 0x0393}, {"Iacute", 0x00CD}, {"Icirc", 0x00CE}, {"Igrave", 0x00CC},
    {"Iota", 0x0399}, {"Iuml", 0x00CF}, {"Kappa", 0x039A}, {"Lambda", 0x039B},
    {"Mu", 0x039C}, {"Ntilde", 0x00D1}, {"Nu", 0x039D}, {"OElig", 0x0152},
    {"Oacute", 0x00D3}, {"Ocirc", 0x00D4}, {"Ograve", 0x00D2}, {"Omega", 0x03A9},
    {"Omicron", 0x039F}, {"Oslash", 0x00D8}, {"Otilde", 0x00D5}, {"Ouml", 0x00D6},
    {"Phi", 0x03A6}, {"Pi", 0x03A0}, {"Prime", 0x2033}, {"Psi", 0x03A8},
    {"Rho", 0x03A1}, {"Scaron", 0x0160}, {"Sigma", 0x03A3}, {"THORN", 0x00DE},
    {"Tau", 0x03A4}, {"Theta", 0x0398}, {"Uacute", 0x00DA}, {"Ucirc", 0x00DB},
    {"Ugrave", 0x00D9}, {"Upsilon", 0x03A5}, {"Uuml", 0x00DC}, {"Xi", 0x039E},
    {"Yacute", 0x00DD}, {"Yuml", 0x0178}, {"Zeta", 0x0396}, {"aacute", 0x00E1},
    {"acirc", 0x00E2}, {"acute", 0x00B4}, {"aelig", 0x00E6}, {"agrave", 0x00E0},
    {"alefsym", 0x2135}, {"alpha", 0x03B1}, {"amp", 0x0026}, {"and", 0x2227},
    {"ang", 0x2220}, {"apos", 0x0027}, {"aring", 0x00E5}, {"asymp", 0x2248},
    {"atilde", 0x00E3}, {"auml", 0x00E4}, {"bdquo", 0x201E}, {"beta", 0x03B2},
    {"brvbar", 0x00A6}, {"bull", 0x2022}, {"cap", 0x2229}, {"ccedil", 0x00E7},
    {"cedil", 0x00B8}, {"cent", 0x00A2}, {"chi", 0x03C7}, {"circ", 0x02C6},
    {"clubs", 0x2663}, {"cong", 0x2245}, {"copy", 0x00A9}, {"crarr", 0x21B5},
    {"cup", 0x222A}, {"curren", 0x00A4}, {"dArr", 0x21D3}, {"dagger", 0x2020},
    {"darr", 0x2193}, {"deg", 0x00B0}, {"delta", 0x03B4}, {"diams", 0x2666},
    {"divide", 0x00F7}, {"eacute", 0x00E9}, {"ecirc", 0x00EA}, {"egrave", 0x00E8},
    {"empty", 0x2205}, {"emsp", 0x2003}, {"ensp", 0x2002}, {"epsilon", 0x03B5},
    {"equiv", 0x2261}, {"eta", 0x03B7}, {"eth", 0x00F0}, {"euml", 0x00EB},
    {"euro", 0x20AC}, {"exist", 0x2203}, {"fnof", 0x0192}, {"forall", 0x2200},
    {"frac12", 0x00BD}, {"frac14", 0x00BC}, {"frac34", 0x00BE}, {"frasl", 0x2044},
    {"gamma", 0x03B3}, {"ge", 0x2265}, {"gt", 0x003E}, {"hArr", 0x21D4},
    {"harr", 0x2194}, {"hearts", 0x2665}, {"hellip", 0x2026}, {"iacute", 0x00ED},
    {"icirc", 0x00EE}, {"iexcl", 0x00A1}, {"igrave", 0x00EC}, {"image", 0x2111},
    {"infin", 0x221E}, {"int", 0x222B}, {"iota", 0x03B9}, {"iquest", 0x00BF},
    {"isin", 0x2208}, {"iuml", 0x00EF}, {"kappa", 0x03BA}, {"lArr", 0x21D0},
    {"lambda", 0x03BB}, {"lang", 0x2329}, {"laquo", 0x00AB}, {"larr", 0x2190},
    {"lceil", 0x2308}, {"ldquo", 0x201C}, {"le", 0x2264}, {"lfloor", 0x230A},
    {"lowast", 0x2217}, {"loz", 0x25CA}, {"lrm", 0x200E}, {"lsaquo", 0x2039},
    {"lsquo", 0x2018}, {"lt", 0x003C}, {"macr", 0x00AF}, {"mdash", 0x2014},
    {"micro", 0x00B5}, {"middot", 0x00B7}, {"minus", 0x2212}, {"mu", 0x03BC},
    {"nabla", 0x2207}, {"nbsp", 0x0020}, {"ndash", 0x2013}, {"ne", 0x2260},
    {"ni", 0x220B}, {"not", 0x00AC}, {"notin", 0x2209}, {"nsub", 0x2284},
    {"ntilde", 0x00F1}, {"nu", 0x03BD}, {"oacute", 0x00F3}, {"ocirc", 0x00F4},
    {"oelig", 0x0153}, {"ograve", 0x00F2}, {"oline", 0x203E}, {"omega", 0x03C9},
    {"omicron", 0x03BF}, {"oplus", 0x2295}, {"or", 0x2228}, {"ordf", 0x00AA},
    {"ordm", 0x00BA}, {"oslash", 0x00F8}, {"otilde", 0x00F5}, {"otimes", 0x2297},
    {"ouml", 0x00F6}, {"para", 0x00B6}, {"part", 0x2202}, {"permil", 0x2030},
    {"perp", 0x22A5}, {"phi", 0x03C6}, {"pi", 0x03C0}, {"piv", 0x03D6},
    {"plusmn", 0x00B1}, {"pound", 0x00A3}, {"prime", 0x2032}, {"prod", 0x220F},
    {"prop", 0x221D}, {"psi", 0x03C8}, {"quot", 0x0022}, {"rArr", 0x21D2},
    {"radic", 0x221A}, {"rang", 0x232A}, {"raquo", 0x00BB}, {"rarr", 0x2192},
    {"rceil", 0x2309}, {"rdquo", 0x201D}, {"real", 0x211C}, {"reg", 0x00AE},
    {"rfloor", 0x230B}, {"rho", 0x03C1}, {"rlm", 0x200F}, {"rsaquo", 0x203A},
    {"rsquo", 0x2019}, {"sbquo", 0x201A}, {"scaron", 0x0161}, {"sdot", 0x22C5},
    {"sect", 0x00A7}, {"shy", 0x00AD}, {"sigma", 0x03C3}, {"sigmaf", 0x03C2},
    {"sim", 0x223C}, {"spades", 0x2660}, {"sub", 0x2282}, {"sube", 0x2286},
    {"sum", 0x2211}, {"sup", 0x2283}, {"sup1", 0x00B9}, {"sup2", 0x00B2},
    {"sup3", 0x00B3}, {"supe", 0x2287}, {"szlig", 0x00DF}, {"tau", 0x03C4},
    {"there4", 0x2234}, {"theta", 0x03B8}, {"thetasym", 0x03D1}, {"thinsp", 0x2009},
    {"thorn", 0x00FE}, {"tilde", 0x02DC}, {"times", 0x00D7}, {"trade", 0x2122},
    {"uArr", 0x21D1}, {"uacute", 0x00FA}, {"uarr", 0x2191}, {"ucirc", 0x00FB},
    {"ugrave", 0x00F9}, {"uml", 0x00A8}, {"upsih", 0x03D2}, {"upsilon", 0x03C5},
    {"uuml", 0x00FC}, {"weierp", 0x2118}, {"xi", 0x03BE}, {"yacute", 0x00FD},
    {"yen", 0x00A5}, {"yuml", 0x00FF}, {"zeta", 0x03B6}, {"zwj", 0x200D},
    {"zwnj", 0x200C},
};

constexpr char16_t kWin1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

bool looksLikeAudio(const QString &type, const QString &url)
{
    if (type.startsWith(QStringLiteral("audio/"), Qt::CaseInsensitive))
        return true;
    if (type.startsWith(QStringLiteral("video/"), Qt::CaseInsensitive))
        return false;
    const QString path = QUrl(url).path().toLower();
    return path.endsWith(QStringLiteral(".mp3"))
        || path.endsWith(QStringLiteral(".m4a"))
        || path.endsWith(QStringLiteral(".aac"))
        || path.endsWith(QStringLiteral(".ogg"))
        || path.endsWith(QStringLiteral(".opus"))
        || path.endsWith(QStringLiteral(".wav"))
        || path.endsWith(QStringLiteral(".flac"));
}

bool isAllowedFeedUrl(const QUrl &url, const QUrl &base)
{
    if (!url.isValid())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https"))
        return true;
    return scheme == QLatin1String("file") && base.isLocalFile();
}

void considerAudio(ParsedEpisode &episode, const QString &url, const QString &type, const QUrl &base)
{
    if (url.isEmpty() || !episode.audioUrl.isEmpty())
        return;
    const QUrl resolved = base.resolved(QUrl(url.trimmed()));
    if (!isAllowedFeedUrl(resolved, base))
        return;
    const QString absolute = resolved.toString();
    if (!looksLikeAudio(type, absolute))
        return;
    episode.audioUrl = absolute;
}

QString resolveUrl(const QString &url, const QUrl &base)
{
    const QString trimmed = url.trimmed();
    if (trimmed.isEmpty())
        return {};
    const QUrl resolved = base.resolved(QUrl(trimmed));
    if (!isAllowedFeedUrl(resolved, base))
        return {};
    return resolved.toString();
}

QString plainText(const QString &value)
{
    QString text = value.trimmed();
    if (text.isEmpty())
        return {};
    if (text.contains(QLatin1Char('<'))) {
        static const QRegularExpression breakTag(
            QStringLiteral("<br\\s*/?>"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression closePara(
            QStringLiteral("</p\\s*>"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression anyTag(QStringLiteral("<[^>]+>"));
        text.replace(breakTag, QStringLiteral("\n"));
        text.replace(closePara, QStringLiteral("\n"));
        text.replace(anyTag, QString());
    }
    text = decodeHtmlEntities(text);
    text.replace(QRegularExpression(QStringLiteral("[\t\r ]+")), QStringLiteral(" "));
    text.replace(QRegularExpression(QStringLiteral("\n{3,}")), QStringLiteral("\n\n"));
    return text.trimmed();
}

QString decodeEntityImpl(QStringView name)
{
    if (name.isEmpty())
        return {};
    if (name.startsWith(QLatin1Char('#'))) {
        bool ok = false;
        const bool hex = name.size() >= 2 && (name.at(1) == QLatin1Char('x') || name.at(1) == QLatin1Char('X'));
        const uint code = hex ? name.mid(2).toUInt(&ok, 16) : name.mid(1).toUInt(&ok, 10);
        if (!ok || code == 0 || (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF)
            return {};
        char32_t cp = (code >= 0x80 && code <= 0x9F) ? char32_t(kWin1252[code - 0x80]) : char32_t(code);
        return QString::fromUcs4(&cp, 1);
    }
    const auto *begin = std::begin(kHtmlEntities);
    const auto *end = std::end(kHtmlEntities);
    const auto *it = std::lower_bound(begin, end, name, [](const HtmlEntity &entry, QStringView needle) {
        return QLatin1StringView(entry.name) < needle;
    });
    if (it != end && QLatin1StringView(it->name) == name)
        return QString(QChar(it->code));
    return {};
}


void preferDescription(ParsedEpisode &episode, const QString &value)
{
    const QString plain = plainText(value);
    if (plain.isEmpty())
        return;
    if (episode.description.isEmpty() || plain.size() > episode.description.size())
        episode.description = plain;
}

void considerImage(ParsedEpisode &episode, const QString &url, const QUrl &base)
{
    if (url.isEmpty() || !episode.imageUrl.isEmpty())
        return;
    episode.imageUrl = resolveUrl(url, base);
}

// Qt's RFC 2822 parser only accepts numeric offsets. Map RFC 822 named zones;
// unknown names and military letters (A-I, K-Z) become UTC.
QString withNumericZone(const QString &text)
{
    int i = text.size();
    while (i > 0 && text.at(i - 1).isLetter())
        --i;
    if (i == text.size() || i == 0 || !text.at(i - 1).isSpace())
        return text;
    const QString name = text.mid(i).toUpper();
    QLatin1String offset("+0000");
    if (name == QLatin1String("EST"))
        offset = QLatin1String("-0500");
    else if (name == QLatin1String("EDT"))
        offset = QLatin1String("-0400");
    else if (name == QLatin1String("CST"))
        offset = QLatin1String("-0600");
    else if (name == QLatin1String("CDT"))
        offset = QLatin1String("-0500");
    else if (name == QLatin1String("MST"))
        offset = QLatin1String("-0700");
    else if (name == QLatin1String("MDT"))
        offset = QLatin1String("-0600");
    else if (name == QLatin1String("PST"))
        offset = QLatin1String("-0800");
    else if (name == QLatin1String("PDT"))
        offset = QLatin1String("-0700");
    return text.left(i) + offset;
}

// Qt also rejects a weekday that does not match the date (seen in real feeds).
QString stripRfcWeekday(const QString &text)
{
    if (text.size() < 5)
        return text;
    if (!(text.at(0).isLetter() && text.at(1).isLetter() && text.at(2).isLetter()
          && text.at(3) == QLatin1Char(',')))
        return text;
    int i = 4;
    while (i < text.size() && text.at(i).isSpace())
        ++i;
    return text.mid(i);
}
}

qint64 parsePublished(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return 0;
    QDateTime dt = QDateTime::fromString(trimmed, Qt::RFC2822Date);
    if (!dt.isValid()) {
        const QString numeric = withNumericZone(trimmed);
        dt = QDateTime::fromString(numeric, Qt::RFC2822Date);
        if (!dt.isValid())
            dt = QDateTime::fromString(stripRfcWeekday(numeric), Qt::RFC2822Date);
    }
    if (!dt.isValid())
        dt = QDateTime::fromString(trimmed, Qt::ISODate);
    if (!dt.isValid())
        dt = QDateTime::fromString(trimmed, Qt::ISODateWithMs);
    if (!dt.isValid())
        return 0;
    return dt.toSecsSinceEpoch();
}

int parseDuration(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return 0;
    const QStringList parts = trimmed.split(QLatin1Char(':'));
    bool ok = false;
    if (parts.size() == 1) {
        const int seconds = parts.at(0).toInt(&ok);
        return ok ? seconds : 0;
    }
    if (parts.size() == 2)
        return parts.at(0).toInt() * 60 + parts.at(1).toInt();
    if (parts.size() == 3)
        return parts.at(0).toInt() * 3600 + parts.at(1).toInt() * 60 + parts.at(2).toInt();
    return 0;
}

std::optional<ParsedShow> parseFeed(const QByteArray &xml, const QUrl &base, QString *error,
                                    const FeedParseOptions *options, bool *stoppedEarly)
{
    if (stoppedEarly)
        *stoppedEarly = false;
    const QByteArray trimmed = xml.trimmed();
    if (trimmed.startsWith("<!DOCTYPE") || trimmed.startsWith("<html")
        || trimmed.startsWith("<HTML") || trimmed.startsWith("<!doctype")) {
        if (error)
            *error = QStringLiteral("That page is not a podcast feed. Paste the feed address itself.");
        return std::nullopt;
    }

    QXmlStreamReader reader(xml);
    ParsedShow show;
    ParsedEpisode current;
    QStringList stack;
    QString text;
    bool sawFeed = false;
    // Early stop bookkeeping (see FeedParseOptions).
    const bool canStop = options && options->knownGuids && options->stopAfterKnown > 0;
    bool newestFirst = true;
    qint64 lastPublished = 0;
    int knownRun = 0;
    bool stopped = false;

    auto inEpisode = [&stack]() {
        return stack.contains(QStringLiteral("item")) || stack.contains(QStringLiteral("entry"));
    };

    while (!reader.atEnd()) {
        if (options && options->cancel && options->cancel->load(std::memory_order_relaxed)) {
            if (error)
                *error = QStringLiteral("cancelled");
            return std::nullopt;
        }
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QString name = reader.name().toString();
            stack.append(name);
            text.clear();
            sawFeed = sawFeed || name == QStringLiteral("rss") || name == QStringLiteral("feed")
                || name == QStringLiteral("channel");
            const auto attrs = reader.attributes();
            const bool itunes = reader.namespaceUri().toString().contains(QStringLiteral("itunes"))
                || reader.prefix() == QStringLiteral("itunes");
            const bool media = reader.namespaceUri().toString().contains(QStringLiteral("mrss"))
                || reader.prefix() == QStringLiteral("media");

            if (inEpisode()) {
                if (itunes && name == QStringLiteral("image"))
                    considerImage(current, attrs.value(QStringLiteral("href")).toString(), base);
                if (media && name == QStringLiteral("thumbnail"))
                    considerImage(current, attrs.value(QStringLiteral("url")).toString(), base);
                if (name == QStringLiteral("enclosure"))
                    considerAudio(current, attrs.value(QStringLiteral("url")).toString(),
                                  attrs.value(QStringLiteral("type")).toString(), base);
                else if (media && name == QStringLiteral("content")) {
                    const QString type = attrs.value(QStringLiteral("type")).toString();
                    const QString medium = attrs.value(QStringLiteral("medium")).toString();
                    const QString url = attrs.value(QStringLiteral("url")).toString();
                    if (medium == QStringLiteral("image")
                        || type.startsWith(QStringLiteral("image/"), Qt::CaseInsensitive))
                        considerImage(current, url, base);
                    else
                        considerAudio(current, url, type, base);
                } else if (name == QStringLiteral("link")
                         && attrs.value(QStringLiteral("rel")) == QStringLiteral("enclosure"))
                    considerAudio(current, attrs.value(QStringLiteral("href")).toString(),
                                  attrs.value(QStringLiteral("type")).toString(), base);
            } else if (itunes && name == QStringLiteral("image") && show.imageUrl.isEmpty()) {
                show.imageUrl = resolveUrl(attrs.value(QStringLiteral("href")).toString(), base);
            }
        } else if (token == QXmlStreamReader::Characters) {
            text += reader.text();
        } else if (token == QXmlStreamReader::EndElement) {
            const QString name = reader.name().toString();
            const QString value = text.trimmed();
            const bool episode = inEpisode();
            const bool contentNs = reader.namespaceUri().toString().contains(QStringLiteral("content"))
                || reader.prefix() == QStringLiteral("content");
            const bool itunesEnd = reader.namespaceUri().toString().contains(QStringLiteral("itunes"))
                || reader.prefix() == QStringLiteral("itunes");
            if (episode && name == QStringLiteral("title") && current.title.isEmpty())
                current.title = decodeHtmlEntities(value);
            else if (episode && (name == QStringLiteral("guid") || name == QStringLiteral("id"))
                     && current.guid.isEmpty())
                current.guid = value;
            else if (episode && current.published == 0
                     && (name == QStringLiteral("pubDate") || name == QStringLiteral("published")
                         || name == QStringLiteral("updated")))
                current.published = parsePublished(value);
            else if (episode && name == QStringLiteral("duration") && current.durationSecs == 0)
                current.durationSecs = parseDuration(value);
            else if (episode && contentNs && name == QStringLiteral("encoded"))
                preferDescription(current, value);
            else if (episode && name == QStringLiteral("description"))
                preferDescription(current, value);
            else if (episode && name == QStringLiteral("summary")
                     && (itunesEnd || !contentNs))
                preferDescription(current, value);
            else if (episode && name == QStringLiteral("content")
                     && reader.prefix() != QStringLiteral("media")
                     && !reader.namespaceUri().toString().contains(QStringLiteral("mrss")))
                preferDescription(current, value);
            else if (episode && name == QStringLiteral("url") && stack.contains(QStringLiteral("image")))
                considerImage(current, value, base);
            else if (!episode && name == QStringLiteral("title") && show.title.isEmpty())
                show.title = decodeHtmlEntities(value);
            else if (!episode && name == QStringLiteral("author") && show.author.isEmpty())
                show.author = decodeHtmlEntities(value);
            else if (!episode && show.description.isEmpty() && !stack.contains(QStringLiteral("image"))
                     && (name == QStringLiteral("description") || name == QStringLiteral("summary")
                         || name == QStringLiteral("subtitle")))
                show.description = plainText(value);
            else if (!episode && name == QStringLiteral("url") && stack.contains(QStringLiteral("image"))
                     && show.imageUrl.isEmpty())
                show.imageUrl = resolveUrl(value, base);

            if (name == QStringLiteral("item") || name == QStringLiteral("entry")) {
                if (!current.audioUrl.isEmpty()) {
                    if (current.guid.isEmpty())
                        current.guid = current.audioUrl;
                    if (current.title.isEmpty())
                        current.title = QStringLiteral("Untitled");
                    show.episodes.append(current);
                    if (canStop) {
                        if (current.published == 0
                            || (lastPublished != 0 && current.published > lastPublished))
                            newestFirst = false;
                        lastPublished = current.published;
                        knownRun = options->knownGuids->contains(current.guid) ? knownRun + 1 : 0;
                        stopped = newestFirst && knownRun >= options->stopAfterKnown
                            && !show.title.isEmpty() && !show.imageUrl.isEmpty();
                    }
                }
                current = {};
            }
            if (!stack.isEmpty())
                stack.removeLast();
            text.clear();
            if (stopped)
                break;
        }
    }
    if (stoppedEarly)
        *stoppedEarly = stopped;

    if (reader.hasError() && show.episodes.isEmpty() && show.title.isEmpty()) {
        if (error)
            *error = QStringLiteral("Could not read that feed.");
        return std::nullopt;
    }
    if (!sawFeed || show.title.isEmpty()) {
        if (error)
            *error = QStringLiteral("That address is not a podcast feed.");
        return std::nullopt;
    }
    if (show.imageUrl.isEmpty()) {
        for (const auto &episode : show.episodes) {
            if (!episode.imageUrl.isEmpty()) {
                show.imageUrl = episode.imageUrl;
                break;
            }
        }
    }
    return show;
}

QStringList parseOpml(const QByteArray &xml, QString *error)
{
    QXmlStreamReader reader(xml);
    QStringList urls;
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement() || reader.name() != QStringLiteral("outline"))
            continue;
        const auto attrs = reader.attributes();
        QString url = attrs.value(QStringLiteral("xmlUrl")).toString().trimmed();
        if (url.isEmpty())
            url = attrs.value(QStringLiteral("xmlurl")).toString().trimmed();
        if (!url.isEmpty() && !urls.contains(url))
            urls.append(url);
    }
    if (reader.hasError() && urls.isEmpty()) {
        if (error)
            *error = QStringLiteral("Could not read that OPML file.");
        return {};
    }
    if (urls.isEmpty() && error)
        *error = QStringLiteral("That OPML file has no feeds.");
    return urls;
}

QByteArray writeOpml(const QList<ShowRow> &shows)
{
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.setAutoFormatting(true);
    w.writeStartDocument();
    w.writeStartElement(QStringLiteral("opml"));
    w.writeAttribute(QStringLiteral("version"), QStringLiteral("2.0"));
    w.writeStartElement(QStringLiteral("head"));
    w.writeTextElement(QStringLiteral("title"), QStringLiteral("OmaEar subscriptions"));
    w.writeTextElement(QStringLiteral("dateCreated"),
                       QDateTime::currentDateTimeUtc().toString(Qt::RFC2822Date));
    w.writeEndElement();
    w.writeStartElement(QStringLiteral("body"));
    for (const ShowRow &row : shows) {
        if (row.feedUrl.isEmpty())
            continue;
        const QString title = row.title.isEmpty() ? row.feedUrl : row.title;
        w.writeEmptyElement(QStringLiteral("outline"));
        w.writeAttribute(QStringLiteral("type"), QStringLiteral("rss"));
        w.writeAttribute(QStringLiteral("text"), title);
        w.writeAttribute(QStringLiteral("title"), title);
        w.writeAttribute(QStringLiteral("xmlUrl"), row.feedUrl);
    }
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

QString decodeHtmlEntity(QStringView name)
{
    return decodeEntityImpl(name);
}

QString decodeHtmlEntities(const QString &text)
{
    if (!text.contains(QLatin1Char('&')))
        return text;
    QString out;
    out.reserve(text.size());
    const int n = text.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('&')) {
            const int limit = qMin(n - 1, i + 16);
            int end = -1;
            for (int j = i + 1; j <= limit; ++j) {
                const QChar ch = text.at(j);
                if (ch == QLatin1Char(';')) {
                    end = j;
                    break;
                }
                if (ch.isSpace() || ch == QLatin1Char('<') || ch == QLatin1Char('&'))
                    break;
            }
            const QString decoded = end > i + 1
                ? decodeEntityImpl(QStringView(text).mid(i + 1, end - i - 1))
                : QString();
            if (!decoded.isEmpty()) {
                out.append(decoded);
                i = end;
                continue;
            }
        }
        out.append(c);
    }
    return out;
}
