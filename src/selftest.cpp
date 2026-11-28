#include "iconprovider.h"
#include <QBuffer>
#include <QImageReader>
#include <QElapsedTimer>
#include <QDir>
#include "covercache.h"
#include <QPainter>
#include <QLinearGradient>
#include "theme.h"
#include "covercache.h"
#include "explore.h"
#include "feed.h"
#include "library.h"
#include "updates.h"
#include "growingmediadevice.h"

#include <QUrl>
#include <QUrlQuery>

#include <QCoreApplication>
#include <QEventLoop>
#include <QHostAddress>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QLocale>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QNetworkDiskCache>
#include "netaccess.h"
#include "backend.h"
#include "player.h"
#include "search.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>
#include <algorithm>
#include <functional>

namespace {
int g_fails = 0;

void check(bool ok, const char *what)
{
    if (ok)
        return;
    ++g_fails;
    fprintf(stderr, "FAIL %s\n", what);
}
}

int runRefreshSelfTest(); // refreshtest.cpp
int runParallelRefreshSelfTest(); // paralleltest.cpp

int runSelfTest(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("omaear-selftest"));

    {
        // OKLCH tints: zero nudge round-trips; hue survives lightness nudges.
        for (const char *hex : {"#1a1b26", "#7aa2f7", "#e0af68", "#ffffff", "#000000", "#fdf6e3"}) {
            const QColor c = QColor::fromString(QLatin1String(hex));
            const QColor rt = Theme::oklchNudge(c, 0);
            check(qAbs(rt.red() - c.red()) <= 1 && qAbs(rt.green() - c.green()) <= 1 && qAbs(rt.blue() - c.blue()) <= 1,
                  "oklch round-trip");
        }
        const QColor blue(QStringLiteral("#7aa2f7"));
        const QColor bluer = Theme::oklchNudge(blue, 0.08);
        check(bluer.lightnessF() > blue.lightnessF() && qAbs(bluer.hsvHue() - blue.hsvHue()) <= 6, "oklch blue stays blue");
        const QColor yellow(QStringLiteral("#e0af68"));
        const QColor yd = Theme::oklchNudge(yellow, -0.1);
        check(yd.value() < yellow.value() && qAbs(yd.hsvHue() - yellow.hsvHue()) <= 6, "oklch yellow darkens in hue");
    }
    {
        // Popup colours, read the way Omarchy's Color.qml reads shell.toml.
        check(Theme::parseShellColor(QStringLiteral("rgba(33ccffee)")) == QColor(QStringLiteral("#33ccff")), "shell colour: rgba()");
        check(Theme::parseShellColor(QStringLiteral("rgb(7aa2f7)")) == QColor(QStringLiteral("#7aa2f7")), "shell colour: rgb()");
        check(Theme::parseShellColor(QStringLiteral("#7aa2f7")) == QColor(QStringLiteral("#7aa2f7")), "shell colour: #hex");
        check(Theme::parseShellColor(QStringLiteral("0xee33ccff")) == QColor(QStringLiteral("#33ccff")), "shell colour: 0xAARRGGBB");
        check(!Theme::parseShellColor(QStringLiteral("")).isValid() && !Theme::parseShellColor(QStringLiteral("45deg")).isValid()
                  && !Theme::parseShellColor(QStringLiteral("hyprland.active-border")).isValid(),
              "shell colour: nothing usable is invalid");
        const QHash<QString, QString> sh = Theme::parseShellToml(QStringLiteral(
            "# comment\n[hyprland]\nactive-border            = \"rgba(33ccffee) rgba(00ff99ee) 45deg\"  # gradient\n"
            "[popups]\nbackground = \"#1a1b26\"\nbackground-alpha = 1.0\nborder = \"hyprland.active-border\"\nborder-alpha = 0.5\n"
            "# border-width = 2\n[font]\nbase-size = 12\n"));
        check(sh.value(QStringLiteral("popups.border")) == QLatin1String("hyprland.active-border")
                  && sh.value(QStringLiteral("hyprland.active-border")) == QLatin1String("rgba(33ccffee) rgba(00ff99ee) 45deg")
                  && sh.value(QStringLiteral("popups.border-alpha")) == QLatin1String("0.5")
                  && sh.value(QStringLiteral("font.base-size")) == QLatin1String("12")
                  && !sh.contains(QStringLiteral("popups.border-width")),
              "shell.toml parser: sections, quoted and bare values, comments");
        const QHash<QString, QColor> pal{{QStringLiteral("foreground"), QColor(QStringLiteral("#a9b1d6"))},
                                         {QStringLiteral("accent"), QColor(QStringLiteral("#7aa2f7"))},
                                         {QStringLiteral("background"), QColor(QStringLiteral("#1a1b26"))}};
        check(Theme::resolveShellColor(QStringLiteral("hyprland.active-border"), sh, pal) == QColor(QStringLiteral("#33ccff")),
              "shell colour: popups.border -> hyprland.active-border -> first gradient stop");
        check(Theme::resolveShellColor(QStringLiteral("accent"), sh, pal) == QColor(QStringLiteral("#7aa2f7"))
                  && Theme::resolveShellColor(QStringLiteral("text"), sh, pal) == QColor(QStringLiteral("#a9b1d6")),
              "shell colour: palette roles (accent, text = foreground)");
        const QHash<QString, QString> loop{{QStringLiteral("a.x"), QStringLiteral("b.y")}, {QStringLiteral("b.y"), QStringLiteral("a.x")}};
        check(!Theme::resolveShellColor(QStringLiteral("a.x"), loop, pal).isValid(), "shell colour: a role loop ends instead of hanging");

        // hyprctl -j --batch "getoption decoration:rounding;getoption animations:enabled"
        int rounding = -1;
        int anim = -1;
        Theme::parseHyprBatch(
            QByteArrayLiteral("{\n    \"option\": \"decoration:rounding\",\n    \"int\": 8,\n    \"set\": true\n}\n\n"
                              "{\n    \"option\": \"animations:enabled\",\n    \"bool\": false,\n    \"set\": true\n}\n"),
            &rounding, &anim);
        check(rounding == 8 && anim == 0, "hypr batch: parses decoration:rounding and animations:enabled=false");
        Theme::parseHyprBatch(
            QByteArrayLiteral("{\"option\":\"animations:enabled\",\"bool\":true}{\"option\":\"decoration:rounding\",\"int\":0}"),
            &rounding, &anim);
        check(rounding == 0 && anim == 1, "hypr batch: parses compact adjacent objects and animations:enabled=true");
        Theme::parseHyprBatch(QByteArrayLiteral("not json {"), &rounding, &anim);
        check(rounding == -1 && anim == -1, "hypr batch: malformed input leaves outputs -1");

        // ExploreModel::updateLookup fills in genre, trackCount, and released without clobbering.
        ExploreModel em;
        ExploreResult chartRow;
        chartRow.id = 42;
        chartRow.title = QStringLiteral("Chart Show");
        chartRow.genre = QStringLiteral("Arts");
        em.setRows({chartRow});
        QList<int> changedRoles;
        QObject::connect(&em, &QAbstractItemModel::dataChanged, &em,
                         [&](const QModelIndex &, const QModelIndex &, const QList<int> &roles) { changedRoles = roles; });
        ExploreResult lookupRow;
        lookupRow.id = 42;
        lookupRow.feedUrl = QStringLiteral("https://example.com/feed.xml");
        lookupRow.genre = QStringLiteral("Technology");
        lookupRow.trackCount = 18;
        lookupRow.released = 1793921400;
        em.updateLookup(0, lookupRow);
        check(em.data(em.index(0), ExploreModel::FeedUrlRole).toString() == QLatin1String("https://example.com/feed.xml")
                  && em.data(em.index(0), ExploreModel::GenreRole).toString() == QLatin1String("Technology")
                  && em.data(em.index(0), ExploreModel::TrackCountRole).toInt() == 18
                  && em.data(em.index(0), ExploreModel::ReleasedRole).toLongLong() == 1793921400
                  && changedRoles.contains(ExploreModel::GenreRole)
                  && changedRoles.contains(ExploreModel::TrackCountRole)
                  && changedRoles.contains(ExploreModel::ReleasedRole),
              "explore model: updateLookup updates genre, trackCount, and released in place");
        changedRoles.clear();
        ExploreResult partial;
        partial.id = 42;
        em.updateLookup(0, partial);
        check(changedRoles.isEmpty() && em.data(em.index(0), ExploreModel::TrackCountRole).toInt() == 18,
              "explore model: empty lookup never clobbers populated metadata");
    }
    check(parseDuration(QStringLiteral("90")) == 90, "duration seconds");
    check(parseDuration(QStringLiteral("1:02:03")) == 3723, "duration hms");
    check(parseDuration(QStringLiteral("12:34")) == 754, "duration ms");
    check(parsePublished(QStringLiteral("Wed, 10 Jun 2026 12:00:00 +0000")) == 1781092800, "rfc2822");
    check(parsePublished(QStringLiteral("2026-01-02T00:00:00Z")) == 1767312000, "iso");
    check(parsePublished(QStringLiteral("Thu, 05 Nov 2026 23:30:00 GMT")) == 1793921400, "zone GMT");
    check(parsePublished(QStringLiteral("Thu, 05 Nov 2026 23:30:00 UT")) == 1793921400, "zone UT");
    check(parsePublished(QStringLiteral("Thu, 05 Nov 2026 23:30:00 Z")) == 1793921400, "zone Z");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 PST")) == 1785520943, "zone PST");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 PDT")) == 1785517343, "zone PDT");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 EST")) == 1785510143, "zone EST");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 EDT")) == 1785506543, "zone EDT");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 CST")) == 1785513743, "zone CST");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 CDT")) == 1785510143, "zone CDT");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 MST")) == 1785517343, "zone MST");
    check(parsePublished(QStringLiteral("Fri, 31 Jul 2026 10:02:23 MDT")) == 1785513743, "zone MDT");
    check(parsePublished(QStringLiteral("Wed, 10 Jun 2026 12:00:00 A")) == 1781092800, "military A as UTC");
    check(parsePublished(QStringLiteral("Wed, 10 Jun 2026 12:00:00 Foo")) == 1781092800, "unknown zone as UTC");
    check(parsePublished(QStringLiteral("Sun, 6 Mar 2022 19:08:44 PST")) == 1646622524, "PST single-digit day");
    check(parsePublished(QStringLiteral("Mon, 9 Nov 2026 10:45:00 +0000")) == 1794221100, "single-digit day");
    check(parsePublished(QStringLiteral("10 Jun 2026 12:00:00 +0000")) == 1781092800, "missing weekday");
    check(parsePublished(QStringLiteral("Wed, 10 Jun 2026 12:00 +0000")) == 1781092800, "missing seconds");
    check(parsePublished(QStringLiteral("10 Jun 2026 12:00 GMT")) == 1781092800, "GMT missing weekday and seconds");
    // 26 Aug 2024 was a Monday; Qt rejects the wrong weekday unless we strip it.
    check(parsePublished(QStringLiteral("Sun, 26 Aug 2024 08:30:00 -0700")) == 1724686200, "wrong weekday");
    check(parsePublished(QStringLiteral("not a date")) == 0, "garbage date");

    {
        // A normal refresh overwrites published_at, so a stored 0 is repaired once the feed parses.
        QTemporaryDir datedDir;
        Library datedLib(datedDir.filePath(QStringLiteral("dates.db")));
        check(datedLib.isOpen(), "date library open");
        if (datedLib.isOpen()) {
            const qint64 when = parsePublished(QStringLiteral("Thu, 05 Nov 2026 23:30:00 GMT"));
            ParsedShow show;
            show.title = QStringLiteral("Dated");
            show.author = QStringLiteral("Ada");
            show.imageUrl = QStringLiteral("https://example.com/cover.jpg");
            ParsedEpisode ep;
            ep.guid = QStringLiteral("gmt-1");
            ep.title = QStringLiteral("One");
            ep.audioUrl = QStringLiteral("https://example.com/gmt.mp3");
            ep.published = when;
            show.episodes.append(ep);
            const qint64 showId = datedLib.upsertShow(QStringLiteral("https://example.com/gmt.xml"), show);
            check(showId != 0 && datedLib.episodes(showId).at(0).published == when, "store parsed GMT date");
            show.episodes[0].published = 0;
            datedLib.upsertShow(QStringLiteral("https://example.com/gmt.xml"), show);
            check(datedLib.episodes(showId).at(0).published == 0, "refresh can store a 0 date");
            show.episodes[0].published = when;
            datedLib.upsertShow(QStringLiteral("https://example.com/gmt.xml"), show);
            check(datedLib.episodes(showId).at(0).published == when, "refresh rewrites a stored 0 date");
        }
    }

    const QByteArray rss = R"(<?xml version="1.0"?>
<rss version="2.0" xmlns:itunes="http://www.itunes.com/dtds/podcast-1.0.dtd"
     xmlns:content="http://purl.org/rss/1.0/modules/content/"
     xmlns:media="http://search.yahoo.com/mrss/">
<channel>
<title>Sample Show</title>
<itunes:author>Ada</itunes:author>
<itunes:image href="https://example.com/cover.jpg"/>
<item>
  <title>Newest</title>
  <guid>n</guid>
  <pubDate>Wed, 10 Jun 2026 12:00:00 +0000</pubDate>
  <itunes:duration>1:02:03</itunes:duration>
  <description>Short blurb</description>
  <content:encoded><![CDATA[<p>Full <b>episode</b> notes.</p>]]></content:encoded>
  <itunes:image href="https://example.com/ep-n.jpg"/>
  <enclosure url="https://example.com/n.mp3" type="audio/mpeg"/>
</item>
<item>
  <title>Middle</title>
  <guid>m</guid>
  <pubDate>Wed, 03 Jun 2026 12:00:00 +0000</pubDate>
  <itunes:duration>90</itunes:duration>
  <itunes:summary>Middle summary only</itunes:summary>
  <media:thumbnail url="https://example.com/ep-m.jpg"/>
  <enclosure url="https://example.com/m.mp3" type="audio/mpeg"/>
</item>
<item>
  <title>Older</title>
  <guid>o</guid>
  <pubDate>Wed, 27 May 2026 12:00:00 +0000</pubDate>
  <enclosure url="https://example.com/o.m4a" type="audio/mp4"/>
</item>
<item>
  <title>Clip</title>
  <guid>v</guid>
  <pubDate>Fri, 01 May 2026 12:00:00 +0000</pubDate>
  <enclosure url="https://example.com/v.mp4" type="video/mp4"/>
</item>
</channel>
</rss>)";

    QString error;
    const auto parsed = parseFeed(rss, QUrl(QStringLiteral("https://example.com/feed.xml")), &error);
    check(parsed.has_value(), "parse rss");
    if (parsed) {
        check(parsed->title == QStringLiteral("Sample Show"), "show title");
        check(parsed->author == QStringLiteral("Ada"), "author");
        check(parsed->imageUrl == QStringLiteral("https://example.com/cover.jpg"), "cover");
        check(parsed->episodes.size() == 3, "audio episodes only");
        if (parsed->episodes.size() == 3) {
            check(parsed->episodes.at(0).title == QStringLiteral("Newest"), "newest title");
            check(parsed->episodes.at(0).durationSecs == 3723, "newest duration");
            check(parsed->episodes.at(0).published > parsed->episodes.at(1).published, "date order");
            check(parsed->episodes.at(0).description.contains(QStringLiteral("Full episode notes")),
                  "content:encoded preferred");
            check(parsed->episodes.at(0).imageUrl == QStringLiteral("https://example.com/ep-n.jpg"),
                  "itunes episode image");
            check(parsed->episodes.at(1).description == QStringLiteral("Middle summary only"),
                  "itunes summary");
            check(parsed->episodes.at(1).imageUrl == QStringLiteral("https://example.com/ep-m.jpg"),
                  "media thumbnail");
            check(parsed->episodes.at(2).description.isEmpty(), "missing description stays empty");
            check(parsed->episodes.at(2).audioUrl.endsWith(QStringLiteral("o.m4a")), "m4a kept");
        }
    }

    const auto html = parseFeed("<!DOCTYPE html><html></html>", QUrl(), &error);
    check(!html.has_value(), "reject html");

    const auto atom = parseFeed(R"(<feed xmlns="http://www.w3.org/2005/Atom">
<title>Atom Show</title>
<entry>
<title>One</title>
<id>one</id>
<published>2026-01-02T00:00:00Z</published>
<link rel="enclosure" type="audio/mpeg" href="https://example.com/one.mp3"/>
</entry>
</feed>)",
                                QUrl(QStringLiteral("https://example.com/atom")), &error);
    check(atom.has_value() && atom->episodes.size() == 1, "atom enclosure");

    const QStringList opml = parseOpml(R"(<opml version="2.0"><body>
<outline text="A" xmlUrl="https://example.com/a.xml"/>
<outline text="Folder">
  <outline text="B" xmlUrl="https://example.com/b.xml"/>
</outline>
<outline text="A again" xmlUrl="https://example.com/a.xml"/>
</body></opml>)",
                                        &error);
    check(opml.size() == 2, "opml dedupes and nests");

    QTemporaryDir dir;
    check(dir.isValid(), "temp dir");
    Library library(dir.filePath(QStringLiteral("library.db")));
    check(library.isOpen(), "open library");
    if (parsed && library.isOpen()) {
        const qint64 showId = library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
        check(showId != 0, "insert show");
        const auto again = library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
        check(again == showId, "refresh keeps the show");
        {
            const QString coverPath = dir.filePath(QStringLiteral("cover.jpg"));
            QFile cover(coverPath);
            check(cover.open(QIODevice::WriteOnly) && cover.write("fake-cover-bytes-for-cache-test") > 0,
                  "write fake cover");
            cover.close();
            library.setShowImage(showId, parsed->imageUrl, coverPath);
            check(library.showImage(showId) == coverPath, "show image path stored");
            library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
            check(library.showImage(showId) == coverPath, "same cover URL keeps image_path");
            ParsedShow moved = *parsed;
            moved.imageUrl = QStringLiteral("https://example.com/cover-v2.jpg");
            library.upsertShow(QStringLiteral("https://example.com/feed.xml"), moved);
            check(library.showImage(showId) == coverPath, "new cover URL keeps image_path until a replacement is installed");
            check(QFileInfo::exists(coverPath), "cached cover file kept after image URL change");
            // Restore original URL for later episode checks.
            library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
        }
        const auto episodes = library.episodes(showId);
        check(episodes.size() == 3, "stored episodes");
        if (episodes.size() == 3) {
            check(episodes.at(0).description.contains(QStringLiteral("Full episode notes")),
                  "stored description");
            check(episodes.at(0).imageUrl == QStringLiteral("https://example.com/ep-n.jpg"),
                  "stored episode image");
            {
                const qint64 epId = episodes.at(0).id;
                const QString epCover = dir.filePath(QStringLiteral("ep-n.jpg"));
                QFile epFile(epCover);
                check(epFile.open(QIODevice::WriteOnly) && epFile.write("episode-cover-bytes") > 0,
                      "write episode cover");
                epFile.close();
                library.setEpisodeImage(epId, episodes.at(0).imageUrl, epCover);
                check(library.episode(epId).imagePath == epCover, "episode image path stored");
                library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
                check(library.episode(epId).imagePath == epCover,
                      "same episode image URL keeps image_path");
                check(QFileInfo::exists(epCover), "episode cover file kept");
                ParsedShow movedEp = *parsed;
                movedEp.episodes[0].imageUrl = QStringLiteral("https://example.com/ep-n-v2.jpg");
                library.upsertShow(QStringLiteral("https://example.com/feed.xml"), movedEp);
                check(library.episode(epId).imagePath.isEmpty(),
                      "new episode image URL clears image_path");
                check(!QFileInfo::exists(epCover), "stale episode cover file removed");
                library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
            }
            {
                // clearShowImagePath / clearEpisodeImagePath: drop the file and
                // image_path, keep the URL, and a same-URL upsert must not put
                // the cached path back. Ctrl+click force-reload no longer uses
                // these; it keeps the current file until the new one is ready.
                const QString coverPath = dir.filePath(QStringLiteral("cover-force.jpg"));
                QFile cover(coverPath);
                check(cover.open(QIODevice::WriteOnly) && cover.write("force-show-cover") > 0,
                      "write show cover to force-clear");
                cover.close();
                library.setShowImage(showId, parsed->imageUrl, coverPath);
                check(library.showImageUrl(showId) == parsed->imageUrl, "show image url stored");
                library.clearShowImagePath(showId);
                check(library.showImage(showId).isEmpty(), "force-clear drops show image_path");
                check(library.showImageUrl(showId) == parsed->imageUrl, "force-clear keeps show image url");
                check(!QFileInfo::exists(coverPath), "force-clear removes show cover file");
                library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
                check(library.showImage(showId).isEmpty(), "same cover URL stays empty after force-clear");

                const qint64 epId = episodes.at(0).id;
                const QString epCover = dir.filePath(QStringLiteral("ep-force.jpg"));
                QFile epFile(epCover);
                check(epFile.open(QIODevice::WriteOnly) && epFile.write("force-episode-cover") > 0,
                      "write episode cover to force-clear");
                epFile.close();
                const QString epUrl = library.episode(epId).imageUrl;
                library.setEpisodeImage(epId, epUrl, epCover);
                library.clearEpisodeImagePath(epId);
                check(library.episode(epId).imagePath.isEmpty(), "force-clear drops episode image_path");
                check(library.episode(epId).imageUrl == epUrl, "force-clear keeps episode image url");
                check(!QFileInfo::exists(epCover), "force-clear removes episode cover file");
                library.upsertShow(QStringLiteral("https://example.com/feed.xml"), *parsed);
                check(library.episode(epId).imagePath.isEmpty(),
                      "same episode image URL stays empty after force-clear");
            }
            const qint64 newest = episodes.at(0).id;
            const qint64 middle = episodes.at(1).id;
            const qint64 older = episodes.at(2).id;
            check(library.markOlderPlayed(middle) == 1, "mark older");
            check(!library.episode(newest).played, "newest stays unplayed");
            check(!library.episode(middle).played, "chosen episode stays unplayed");
            check(library.episode(older).played, "older is played");
            check(library.markNewerPlayed(middle) == 1, "mark newer");
            check(library.episode(newest).played, "newer is played");
            check(library.markPlayed(middle, true) == 1, "mark one");
            check(library.markAllPlayed(showId) == 0, "mark all finds nothing left");
            check(library.markPlayed(middle, false) == 1, "mark unplayed");
            check(library.markAllPlayed(showId) == 1, "mark all");
            check(library.episode(middle).played, "all played");
            check(library.adjacent(middle, true, false) == older, "adjacent older");
            check(library.adjacent(middle, false, false) == newest, "adjacent newer");
            library.setPosition(middle, 123456);
            check(library.episode(middle).positionMs == 123456, "persist position_ms");
            library.setPosition(middle, 0);
            check(library.episode(middle).positionMs == 0, "clear position_ms");
            // Resume clamp: near-end progress restarts; mid progress is kept for Load.
            library.setPosition(newest, 3723 * 1000 - 1000);
            check(library.episode(newest).positionMs == 3723 * 1000 - 1000, "near-end position stored");
            library.setPosition(newest, 900000);
            check(library.episode(newest).positionMs == 900000, "mid position stored for resume");
            library.setLastPlayedEpisodeId(middle);
            check(library.lastPlayedEpisodeId() == middle, "persist lastPlayed episode id");
            library.setLastPlayedEpisodeId(0);
            check(library.exploreCountry().isEmpty(), "explore country defaults to automatic");
            library.setExploreCountry(QStringLiteral("GB"));
            check(library.exploreCountry() == QStringLiteral("gb"), "explore country persists");
            library.setExploreCountry(QString());
            check(library.exploreCountry().isEmpty(), "explore country back to automatic");
            check(library.updateCheckEnabled(), "updates.check defaults on");
            library.setUpdateCache(QStringLiteral("failed"), QString(), QString(), 10);
            check(library.updateResult() == QStringLiteral("failed"), "update failure cached");
            check(library.updateCheckedAt() == 10, "update check time cached");
            check(library.updateLatest().isEmpty() && library.updateUrl().isEmpty(), "failed check clears version");
            library.setUpdateCache(QStringLiteral("available"), QStringLiteral("0.2.0"),
                                   QStringLiteral("https://github.com/allandehn/omaear/releases/tag/v0.2.0"), 20);
            check(library.updateLatest() == QStringLiteral("0.2.0"), "update version cached");
            check(library.updateUrl().endsWith(QStringLiteral("v0.2.0")), "update url cached");
            check(library.updateCheckedAt() == 20, "update check time replaced");
            check(library.updateCheckEnabled(), "cache write leaves updates.check on");
            check(library.lastPlayedEpisodeId() == 0, "clear lastPlayed episode id");
            library.setLastPlayedEpisodeId(newest);
            check(library.lastPlayedEpisodeId() == newest, "set lastPlayed for restore");
            {
                // A long-lived player notices its library file was replaced (fresh install).
                {
                    // Force refresh: cover URLs leave the HTTP disk cache, other entries stay.
                    QTemporaryDir dir;
                    QNetworkDiskCache cache;
                    cache.setCacheDirectory(dir.path());
                    auto put = [&cache](const QString &u) {
                        QNetworkCacheMetaData md;
                        md.setUrl(QUrl(u));
                        md.setSaveToDisk(true);
                        md.setExpirationDate(QDateTime::currentDateTimeUtc().addDays(30));
                        md.setLastModified(QDateTime::currentDateTimeUtc().addDays(-1));
                        md.setRawHeaders({{"Content-Type", "image/jpeg"}, {"Cache-Control", "max-age=14204435"}});
                        if (QIODevice *d = cache.prepare(md)) { d->write("jpeg"); cache.insert(d); }
                    };
                    const QString cover = QStringLiteral("https://is1-ssl.mzstatic.com/image/thumb/a/b/600x600bb.jpg");
                    const QString tile = QStringLiteral("https://is1-ssl.mzstatic.com/image/thumb/a/b/400x400bb.jpg");
                    const QString other = QStringLiteral("https://is1-ssl.mzstatic.com/image/thumb/c/d/400x400bb.jpg");
                    put(tile); put(other);
                    const bool stored = cache.metaData(QUrl(tile)).isValid() && cache.metaData(QUrl(other)).isValid();
                    const QStringList v = coverUrlVariants(cover);
                    check(v.contains(tile) && v.contains(cover), "cover URL variants include the 400px tile URL");
                    const int removed = removeFromCache(&cache, v);
                    check(stored && removed == 1 && !cache.metaData(QUrl(tile)).isValid() && cache.metaData(QUrl(other)).isValid(),
                          "force refresh removes only the listed cover URLs from the disk cache");
                }
                const QString probe = QDir::tempPath() + QStringLiteral("/omaear-identity-probe");
                QFile::remove(probe);
                check(Library::fileIdentity(probe).isEmpty(), "file identity: missing file has none");
                { QFile f(probe); if (f.open(QIODevice::WriteOnly)) f.write("a"); }
                const QString first = Library::fileIdentity(probe);
                QFile keep(probe);
                const bool held = keep.open(QIODevice::ReadOnly); // like an open sqlite handle
                QFile::remove(probe);
                { QFile f(probe); if (f.open(QIODevice::WriteOnly)) f.write("b"); }
                check(held && !first.isEmpty() && Library::fileIdentity(probe) != first,
                      "file identity: deleted and recreated file differs");
                QFile::remove(probe);
            }
        }

        ParsedShow caughtUp = *parsed;
        caughtUp.title = QStringLiteral("Caught Up");
        for (auto &episode : caughtUp.episodes)
            episode.guid += QStringLiteral("-b");
        const qint64 caughtId = library.upsertShow(QStringLiteral("https://example.com/caught.xml"), caughtUp);
        library.markAllPlayed(caughtId);

        ParsedShow fresh = *parsed;
        fresh.title = QStringLiteral("Fresh");
        fresh.episodes[0].published = parsed->episodes.at(0).published + 86400;
        for (auto &episode : fresh.episodes)
            episode.guid += QStringLiteral("-c");
        library.upsertShow(QStringLiteral("https://example.com/fresh.xml"), fresh);

        if (!library.episodes(showId).isEmpty())
            library.markPlayed(library.episodes(showId).at(0).id, false);
        const auto shelf = library.shows();
        check(shelf.size() == 3, "three shows");
        if (shelf.size() == 3) {
            check(shelf.at(0).title == QStringLiteral("Fresh"), "unheard newest first");
            check(shelf.at(0).unheard > 0, "fresh is unheard");
            check(shelf.at(2).unheard == 0, "caught up is last");
        }
        check(library.shelfView() == QStringLiteral("gallery"), "shelf starts as gallery");
        check(library.shelfColumns() == 6, "shelf starts at six columns");
        check(!library.motionTryout(), "navigation animation defaults off");
        library.setMotionTryout(true);
        check(library.motionTryout(), "navigation animation can be turned on");
        library.setMotionTryout(false);
        check(!library.motionTryout(), "navigation animation persists off");
        library.setShelfView(QStringLiteral("list"));
        library.setShelfColumns(0);
        check(library.shelfView() == QStringLiteral("list"), "shelf list");
        check(library.shelfColumns() == 1, "columns stay at least one");
        library.setShelfColumns(1);
        check(library.shelfColumns() == 1, "one column is allowed");
        library.setShelfColumns(20);
        check(library.shelfColumns() == 10, "columns stay at most ten");
        library.setShelfColumns(10);
        check(library.shelfColumns() == 10, "ten columns is allowed");
        check(library.listCoverSize() == 2, "list cover starts two steps up (Episodes template)");
        // Older libraries kept separate keys (Episodes first, then Shelf); a saved 1 stands in for one.
        library.markCacheMigrationDone(QStringLiteral("shelf.listSize"));
        check(library.listCoverSize() == 1, "an old saved list size carries over to the shared one");
        library.setListCoverSize(3);
        check(library.listCoverSize() == 3, "the shared size wins over the old keys once set");
        library.setListCoverSize(-3);
        check(library.listCoverSize() == 0, "list cover stays at least the smallest");
        library.setListCoverSize(9);
        check(library.listCoverSize() == 4, "list cover stays at most the largest");
        check(library.shelfShowAll(), "shelf eye starts open");
        check(library.episodeShowAll(), "episode eye starts open");
        library.setShelfShowAll(false);
        library.setEpisodeShowAll(false);
        check(!library.shelfShowAll(), "shelf eye closes");
        check(!library.episodeShowAll(), "episode eye closes");
        library.setShelfShowAll(true);
        library.setEpisodeShowAll(true);
        check(library.shelfShowAll(), "shelf eye reopens");
        check(library.episodeShowAll(), "episode eye reopens");
        int unplayed = 0;
        for (const auto &show : library.shows()) {
            for (const auto &episode : library.episodes(show.id)) {
                if (!episode.played)
                    ++unplayed;
            }
        }
        check(unplayed > 0, "library still has unplayed episodes");
        check(library.markLibraryPlayed() == unplayed, "mark every show and episode played");
        for (const auto &show : library.shows()) {
            check(show.unheard == 0, "show is caught up after library mark");
            for (const auto &episode : library.episodes(show.id))
                check(episode.played, "episode is played after library mark");
        }
        check(library.markLibraryPlayed() == 0, "mark library again finds nothing left");
    }

    {
        QTemporaryDir qdir;
        Library qlib(qdir.filePath(QStringLiteral("queue.db")));
        QString qerr;
        const auto parsed = parseFeed(rss, QUrl(QStringLiteral("https://example.com/q.xml")), &qerr);
        if (parsed) {
            const qint64 showId = qlib.upsertShow(QStringLiteral("https://example.com/q.xml"), *parsed);
            const auto eps = qlib.episodes(showId);
            check(eps.size() >= 3, "queue fixture episodes");
            if (eps.size() >= 3) {
                const qint64 a = eps.at(0).id, b = eps.at(1).id, c = eps.at(2).id;
                check(qlib.queueIds().isEmpty(), "queue starts empty");
                qlib.addToQueue(a, false);
                qlib.addToQueue(b, false);
                qlib.addToQueue(c, true);
                check(qlib.queueIds() == QList<qint64>({c, a, b}), "queue add / play next order");
                check(qlib.isQueued(a) && qlib.queueHead() == c, "queue head and membership");
                qlib.addToQueue(a, false);
                check(qlib.queueIds() == QList<qint64>({c, b, a}), "re-add moves to end, no duplicate");
                qlib.setQueueOrder({a, c, b});
                check(qlib.queueIds() == QList<qint64>({a, c, b}), "queue reorder persists");
                check(qlib.removeFromQueue(c) && !qlib.isQueued(c), "queue remove");
                check(!qlib.removeFromQueue(c), "queue remove twice is a no-op");
                // Lifetime: queue is now {a, b}.
                qlib.markPlayed(a, true);
                check(qlib.isQueued(a), "library mark alone keeps it queued");
                check(qlib.queueAfter(a) == b, "next after a queued item is the one after it");
                check(qlib.queueAfter(b) == 0, "nothing after the last queued item");
                check(qlib.queueAfter(c) == a, "unqueued current goes to the queue top");
                qlib.addToQueue(c, false); // {a, b, c}
                check(qlib.finishQueued(b) == c, "finishing b plays c (picked before removal)");
                check(qlib.queueIds() == QList<qint64>({a, c}), "finish removes only the finished one");
                check(qlib.finishQueued(b) == a, "finishing an unqueued episode plays the top");
                check(qlib.queueIds() == QList<qint64>({a, c}), "finishing an unqueued episode removes nothing");
                check(qlib.finishQueued(c) == 0 && qlib.queueIds() == QList<qint64>({a}),
                      "finishing the last item falls back (0) and removes it");
                qlib.addToQueue(b, false); // {a, b}
                const auto rows = qlib.queue();
                check(rows.size() == 2 && rows.at(0).showTitle == QStringLiteral("Sample Show"), "queue rows carry show title");
                qlib.removeShow(showId);
                check(qlib.queueIds().isEmpty(), "removing a show drops its queued episodes");
                qlib.clearQueue();
            }
        }
    }

    {
        QTemporaryDir covers;
        const QString path = covers.filePath(QStringLiteral("episode art.jpg"));
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write("x") > 0, "write cover for url");
        file.close();
        const QString src = localCoverSource(path);
        check(src.startsWith(QStringLiteral("image://covers/")), "cover url scheme");
        check(src.contains(QStringLiteral("?v=")), "cover url has cache bust");
        // Same slash-stripping QQuick applies when it asks the image provider.
        // ?v=<mtime> is only for Qt's Image cache; the provider strips it.
        QString id = QUrl(src).toString(QUrl::RemoveScheme | QUrl::RemoveAuthority | QUrl::RemoveQuery).mid(1);
        id = QUrl::fromPercentEncoding(id.toUtf8());
        if (!id.startsWith(QLatin1Char('/')) && QFileInfo::exists(QLatin1Char('/') + id))
            id.prepend(QLatin1Char('/'));
        check(id == path, "cover url round trip");
        // A rewritten file at the same path must get a new URL so Qt's Image
        // cache does not keep serving the old pixels.
        const QDateTime later = QFileInfo(path).lastModified().addSecs(2);
        check(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write("xy") > 0, "rewrite cover");
        file.close();
        // setFileTime only sticks on a closed-then-reopened file (a write-open
        // close overwrites the mtime).
        check(file.open(QIODevice::ReadOnly)
                  && file.setFileTime(later, QFileDevice::FileModificationTime),
              "bump cover mtime");
        file.close();
        const QString src2 = localCoverSource(path);
        check(src2 != src && src2.contains(QStringLiteral("?v=")), "rewritten cover changes url");
        check(localCoverSource(QString()).isEmpty(), "missing cover has no url");
    }

    {
        check(Explore::normalizeFeedUrl(QStringLiteral("https://www.Example.com/feed/"))
                  == Explore::normalizeFeedUrl(QStringLiteral("http://example.com/feed")), "explore url normalize");
        check(Explore::normalizeFeedUrl(QStringLiteral("https://a.com/x?format=xml"))
                  != Explore::normalizeFeedUrl(QStringLiteral("https://a.com/x")), "explore url keeps query");
        const QByteArray search = R"({"resultCount":1,"results":[{"wrapperType":"track","kind":"podcast",
            "collectionId":173001861,"artistName":"Dan Carlin","collectionName":"Hardcore History",
            "collectionViewUrl":"https://podcasts.apple.com/x","feedUrl":"https://feeds.example.com/h",
            "artworkUrl600":"https://img/600.jpg","releaseDate":"2026-07-31T18:02:00Z","trackCount":13,
            "primaryGenreName":"History"}]})";
        const auto rows = Explore::parseSearch(search);
        check(rows.size() == 1 && rows.at(0).id == 173001861 && rows.at(0).feedUrl == QStringLiteral("https://feeds.example.com/h")
                  && rows.at(0).trackCount == 13 && rows.at(0).released > 0 && rows.at(0).genre == QStringLiteral("History"),
              "explore parse search");
        const QByteArray top = R"({"feed":{"entry":[{"im:name":{"label":"Mørkeland"},"im:artist":{"label":"A"},
            "im:image":[{"label":"https://x/55x55bb.png"},{"label":"https://x/170x170bb.png"}],
            "id":{"label":"https://podcasts.apple.com/dk/podcast/id1","attributes":{"im:id":"1"}},
            "category":{"attributes":{"label":"True Crime"}}}]}})";
        const auto chart = Explore::parseTopChart(top);
        check(chart.size() == 1 && chart.at(0).id == 1 && chart.at(0).cover == QStringLiteral("https://x/600x600bb.png")
                  && chart.at(0).genre == QStringLiteral("True Crime") && chart.at(0).feedUrl.isEmpty(),
              "explore parse top chart");
        int unknown = 0;
        for (const QString &code : Explore::storefronts())
            unknown += QLocale::codeToTerritory(code) == QLocale::AnyTerritory ? 1 : 0;
        check(unknown == 0 && Explore::storefronts().size() >= 40, "explore storefront codes map to territories");
    }

    {
        // Region swap: visit 1 shows the chart cover; visit 2 reads the cache
        // after lookup. The lookup URL must not replace a cover already shown.
        const QByteArray top = R"({"feed":{"entry":[
            {"im:name":{"label":"One"},"im:artist":{"label":"A"},
             "im:image":[{"label":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ab/mza_1.jpg/55x55bb.png"},
                         {"label":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ab/mza_1.jpg/170x170bb.png"}],
             "id":{"label":"https://podcasts.apple.com/sg/podcast/id11","attributes":{"im:id":"11"}},
             "category":{"attributes":{"label":"Society"}}},
            {"im:name":{"label":"Two"},"im:artist":{"label":"B"},
             "im:image":[{"label":"https://feeds.example.com/covers/two.png"}],
             "id":{"label":"https://podcasts.apple.com/sg/podcast/id12","attributes":{"im:id":"12"}}},
            {"im:name":{"label":"Three"},"im:artist":{"label":"C"},
             "id":{"label":"https://podcasts.apple.com/sg/podcast/id13","attributes":{"im:id":"13"}}},
            {"im:name":{"label":"Four"},"im:artist":{"label":"D"},
             "im:image":[{"label":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/cd/mza_4.jpg/170x170bb.png"}],
             "id":{"label":"https://podcasts.apple.com/sg/podcast/id14","attributes":{"im:id":"14"}},
             "category":{"attributes":{"label":"News"}}},
            {"im:name":{"label":"Five"},"im:artist":{"label":"E"},
             "im:image":[{"label":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ef/mza_5.jpg/170x170bb.png"}],
             "im:releaseDate":{"label":"2020-01-01T00:00:00Z"},
             "id":{"label":"https://podcasts.apple.com/sg/podcast/id15","attributes":{"im:id":"15"}},
             "category":{"attributes":{"label":"History"}}}
        ]}})";
        const QByteArray lookup = R"({"resultCount":5,"results":[
            {"wrapperType":"track","kind":"podcast","collectionId":11,"artistName":"A","collectionName":"One",
             "artworkUrl600":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ab/mza_1.jpg/600x600bb.jpg",
             "feedUrl":"https://feeds.example.com/one","trackCount":40,
             "releaseDate":"2026-07-31T18:02:00Z","primaryGenreName":"News"},
            {"wrapperType":"track","kind":"podcast","collectionId":12,"artistName":"B","collectionName":"Two",
             "artworkUrl600":"https://cdn.example.com/two-art.jpg",
             "feedUrl":"https://feeds.example.com/two","trackCount":2,"primaryGenreName":"Comedy"},
            {"wrapperType":"track","kind":"podcast","collectionId":13,"artistName":"C","collectionName":"Three",
             "artworkUrl600":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/gh/mza_3.jpg/600x600bb.jpg",
             "feedUrl":"https://feeds.example.com/three","trackCount":7,"primaryGenreName":"Business"},
            {"wrapperType":"track","kind":"podcast","collectionId":15,"artistName":"E","collectionName":"Five",
             "artworkUrl600":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ef/mza_5.jpg/600x600bb.jpg",
             "feedUrl":"https://feeds.example.com/five","trackCount":9,
             "releaseDate":"2026-08-01T00:00:00Z","primaryGenreName":"Society"},
            {"wrapperType":"track","kind":"podcast","collectionId":99,"artistName":"Z","collectionName":"Extra",
             "artworkUrl600":"https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/zz/mza_9.jpg/600x600bb.jpg",
             "feedUrl":"https://feeds.example.com/extra","trackCount":1}
        ]})";
        auto chart = Explore::parseTopChart(top);
        const auto looked = Explore::parseSearch(lookup);
        check(chart.size() == 5 && looked.size() == 5, "cover identity fixture parses");
        if (chart.size() == 5 && looked.size() == 5) {
            auto byId = [](const QList<ExploreResult> &rows, qint64 id) {
                for (const auto &r : rows)
                    if (r.id == id)
                        return r;
                return ExploreResult{};
            };
            chart[4].feedUrl = QStringLiteral("https://old.example/five.xml");
            const QString applePng = QStringLiteral(
                "https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ab/mza_1.jpg/600x600bb.png");
            const QString appleJpg = QStringLiteral(
                "https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ab/mza_1.jpg/600x600bb.jpg");
            check(chart.at(0).cover == applePng && byId(looked, 11).cover == appleJpg
                      && applePng.left(applePng.size() - 3) == appleJpg.left(appleJpg.size() - 3),
                  "fixture: Apple chart png and lookup jpg differ only by extension");
            auto merged = chart;
            Explore::mergeLookup(merged, looked);
            int shownChanged = 0, emptyFilled = 0;
            bool sameRows = merged.size() == chart.size();
            for (int i = 0; i < chart.size() && i < merged.size(); ++i) {
                sameRows = sameRows && merged.at(i).id == chart.at(i).id && merged.at(i).title == chart.at(i).title;
                if (chart.at(i).cover.isEmpty())
                    emptyFilled += merged.at(i).cover.isEmpty() ? 0 : 1;
                else if (merged.at(i).cover != chart.at(i).cover)
                    ++shownChanged;
            }
            check(sameRows && shownChanged == 0 && emptyFilled == 1,
                  "second visit reuses every cover the first visit showed");
            check(merged.at(0).cover == applePng && merged.at(0).feedUrl == QStringLiteral("https://feeds.example.com/one")
                      && merged.at(0).trackCount == 40 && merged.at(0).genre == QStringLiteral("Society")
                      && merged.at(0).released == byId(looked, 11).released && merged.at(0).released > 0,
                  "lookup fills feed, count and date and leaves the chart cover and genre");
            check(merged.at(1).cover == QStringLiteral("https://feeds.example.com/covers/two.png")
                      && byId(looked, 12).cover == QStringLiteral("https://cdn.example.com/two-art.jpg")
                      && merged.at(1).genre == QStringLiteral("Comedy")
                      && merged.at(1).feedUrl == QStringLiteral("https://feeds.example.com/two")
                      && merged.at(1).trackCount == 2,
                  "a non-Apple cover is not replaced by the lookup URL");
            check(chart.at(2).cover.isEmpty() && merged.at(2).cover == byId(looked, 13).cover
                      && merged.at(2).feedUrl == QStringLiteral("https://feeds.example.com/three")
                      && merged.at(2).genre == QStringLiteral("Business") && merged.at(2).trackCount == 7,
                  "a chart row with no art takes the lookup cover");
            check(merged.at(3).cover == chart.at(3).cover && merged.at(3).feedUrl.isEmpty()
                      && merged.at(3).trackCount == 0 && merged.at(3).genre == QStringLiteral("News"),
                  "a chart row the lookup missed is unchanged");
            check(merged.at(4).cover == chart.at(4).cover
                      && merged.at(4).feedUrl == QStringLiteral("https://feeds.example.com/five")
                      && merged.at(4).trackCount == 9 && merged.at(4).genre == QStringLiteral("History")
                      && chart.at(4).released > 0 && merged.at(4).released == byId(looked, 15).released
                      && merged.at(4).released != chart.at(4).released,
                  "lookup replaces feed and date; chart cover and genre stay");
            {
                QList<ExploreResult> clearFeed = chart.mid(0, 1);
                QList<ExploreResult> emptyLookup = QList<ExploreResult>{byId(looked, 11)};
                clearFeed[0].feedUrl = QStringLiteral("https://old.example/feed");
                emptyLookup[0].feedUrl.clear();
                Explore::mergeLookup(clearFeed, emptyLookup);
                check(clearFeed.at(0).feedUrl.isEmpty() && clearFeed.at(0).cover == applePng,
                      "an empty lookup feed still clears, and the cover stays");
            }
            // Force refresh drops the URL on screen (600 and the 400px tile rewrite),
            // not a sibling extension and not some other host's file.
            const QString shown = merged.at(0).cover;
            QString tile = shown;
            tile.replace(QStringLiteral("/600x600bb."), QStringLiteral("/400x400bb."));
            const QStringList variants = coverUrlVariants(shown);
            const QString plain = merged.at(1).cover;
            check(tile == QStringLiteral("https://is1-ssl.mzstatic.com/image/thumb/Podcasts/v4/ab/mza_1.jpg/400x400bb.png")
                      && variants.contains(shown) && variants.contains(tile) && !variants.contains(appleJpg)
                      && coverUrlVariants(plain) == QStringList{plain},
                  "cover variants follow the shown extension and do not invent another");
            QTemporaryDir dir;
            QNetworkDiskCache cache;
            cache.setCacheDirectory(dir.path());
            auto put = [&cache](const QString &u) {
                QNetworkCacheMetaData md;
                md.setUrl(QUrl(u));
                md.setSaveToDisk(true);
                md.setExpirationDate(QDateTime::currentDateTimeUtc().addDays(30));
                md.setLastModified(QDateTime::currentDateTimeUtc().addDays(-1));
                md.setRawHeaders({{"Content-Type", "image/jpeg"}, {"Cache-Control", "max-age=14204435"}});
                if (QIODevice *d = cache.prepare(md)) { d->write("jpeg"); cache.insert(d); }
            };
            const QString other = QStringLiteral("https://is1-ssl.mzstatic.com/image/thumb/c/d/400x400bb.jpg");
            put(tile);
            put(shown);
            put(appleJpg);
            put(other);
            put(plain);
            const bool stored = cache.metaData(QUrl(tile)).isValid() && cache.metaData(QUrl(shown)).isValid()
                && cache.metaData(QUrl(appleJpg)).isValid() && cache.metaData(QUrl(plain)).isValid();
            const int removed = removeFromCache(&cache, variants);
            const int removedPlain = removeFromCache(&cache, coverUrlVariants(plain));
            check(stored && removed == 2 && removedPlain == 1
                      && !cache.metaData(QUrl(tile)).isValid() && !cache.metaData(QUrl(shown)).isValid()
                      && !cache.metaData(QUrl(plain)).isValid()
                      && cache.metaData(QUrl(appleJpg)).isValid() && cache.metaData(QUrl(other)).isValid(),
                  "force refresh drops the shown cover URLs and leaves other ones");
        }
    }

    {
        // Cover fetches: a local mock counts HTTP requests. Tiles use the 400px
        // rewrite of the cover URL, the same way ExploreView does. No real network.
        QByteArray jpeg;
        {
            QImage img(8, 8, QImage::Format_RGB32);
            img.fill(Qt::red);
            QBuffer buf(&jpeg);
            check(buf.open(QIODevice::WriteOnly) && img.save(&buf, "JPEG", 90) && jpeg.size() > 32,
                  "cover probe jpeg encodes");
        }
        struct CoverProbeServer : QTcpServer {
            QByteArray body;
            int hits = 0;
            QStringList paths;
            QByteArray leftover;
            CoverProbeServer()
            {
                connect(this, &QTcpServer::newConnection, this, [this]() {
                    while (QTcpSocket *s = nextPendingConnection()) {
                        connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                            leftover += s->readAll();
                            const int end = leftover.indexOf("\r\n\r\n") >= 0 ? leftover.indexOf("\r\n\r\n")
                                                                               : leftover.indexOf("\n\n");
                            if (end < 0)
                                return;
                            const QByteArray req = leftover;
                            leftover.clear();
                            const QString first = QString::fromLatin1(req.split('\n').value(0)).trimmed();
                            const QString path = first.section(QLatin1Char(' '), 1, 1);
                            ++hits;
                            paths << path;
                            const QString now = QLocale::c().toString(QDateTime::currentDateTimeUtc(),
                                                                     QStringLiteral("ddd, dd MMM yyyy hh:mm:ss"))
                                + QStringLiteral(" GMT");
                            const QString exp = QLocale::c().toString(QDateTime::currentDateTimeUtc().addDays(30),
                                                                     QStringLiteral("ddd, dd MMM yyyy hh:mm:ss"))
                                + QStringLiteral(" GMT");
                            QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nCache-Control: public, max-age=14204435\r\nDate: ";
                            resp += now.toLatin1();
                            resp += "\r\nExpires: ";
                            resp += exp.toLatin1();
                            resp += "\r\nLast-Modified: Thu, 01 Jan 2026 00:00:00 GMT\r\nETag: \"cover-probe\"\r\nConnection: close\r\nContent-Length: ";
                            resp += QByteArray::number(body.size());
                            resp += "\r\n\r\n";
                            resp += body;
                            s->write(resp);
                            s->flush();
                            s->disconnectFromHost();
                        });
                        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                    }
                });
            }
        };
        CoverProbeServer server;
        server.body = jpeg;
        check(server.listen(QHostAddress::LocalHost, 0), "cover probe server listens");
        const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        auto art = [&](const char *id, const char *ext) {
            return origin + QStringLiteral("/image/thumb/%1/600x600bb.%2").arg(QLatin1String(id), QLatin1String(ext));
        };
        auto tileOf = [](QString cover) {
            cover.replace(QStringLiteral("/600x600bb."), QStringLiteral("/400x400bb."));
            return cover;
        };
        auto tilesOf = [&](const QList<ExploreResult> &rows) {
            QStringList urls;
            for (const auto &r : rows)
                if (!r.cover.isEmpty())
                    urls << tileOf(r.cover);
            return urls;
        };
        auto overwriteCovers = [](QList<ExploreResult> rows, const QList<ExploreResult> &lookup) {
            QHash<qint64, QString> cover;
            for (const auto &r : lookup)
                if (!r.cover.isEmpty())
                    cover.insert(r.id, r.cover);
            for (auto &r : rows) {
                const auto it = cover.constFind(r.id);
                if (it != cover.constEnd())
                    r.cover = it.value();
            }
            return rows;
        };
        auto fetchAll = [](QNetworkAccessManager &nam, const QStringList &urls) {
            int ok = 0;
            for (const QString &u : urls) {
                QNetworkRequest req{QUrl(u)};
                QNetworkReply *reply = nam.get(req);
                QEventLoop loop;
                QTimer::singleShot(4000, &loop, &QEventLoop::quit);
                QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
                loop.exec();
                const QByteArray body = reply->readAll();
                if (reply->isFinished() && reply->error() == QNetworkReply::NoError
                    && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200
                    && !body.isEmpty())
                    ++ok;
                reply->deleteLater();
                QCoreApplication::processEvents();
            }
            return ok;
        };
        auto attachCache = [](QNetworkAccessManager &nam, const QString &path) {
            auto *cache = new QNetworkDiskCache(&nam);
            cache->setCacheDirectory(path);
            cache->setMaximumCacheSize(64LL * 1024 * 1024);
            nam.setCache(cache);
        };
        auto takeHits = [&]() {
            const int n = server.hits;
            server.hits = 0;
            server.paths.clear();
            return n;
        };
        takeHits();

        auto chartA = Explore::parseTopChart(QStringLiteral(R"({"feed":{"entry":[
            {"im:name":{"label":"A1"},"im:artist":{"label":"A"},
             "im:image":[{"label":"%1"}],
             "id":{"label":"u","attributes":{"im:id":"11"}}},
            {"im:name":{"label":"A2"},"im:artist":{"label":"A"},
             "im:image":[{"label":"%2"}],
             "id":{"label":"u","attributes":{"im:id":"12"}}},
            {"im:name":{"label":"A3"},"im:artist":{"label":"A"},
             "im:image":[{"label":"%3"}],
             "id":{"label":"u","attributes":{"im:id":"13"}}},
            {"im:name":{"label":"A4"},"im:artist":{"label":"A"},
             "im:image":[{"label":"%4"}],
             "id":{"label":"u","attributes":{"im:id":"14"}}}
        ]}})").arg(art("a1", "png"), art("a2", "png"), art("a3", "png"), art("a4", "png")).toUtf8());
        const auto lookA = Explore::parseSearch(QStringLiteral(R"({"results":[
            {"wrapperType":"track","kind":"podcast","collectionId":11,"collectionName":"A1","artistName":"A","artworkUrl600":"%1"},
            {"wrapperType":"track","kind":"podcast","collectionId":12,"collectionName":"A2","artistName":"A","artworkUrl600":"%2"},
            {"wrapperType":"track","kind":"podcast","collectionId":13,"collectionName":"A3","artistName":"A","artworkUrl600":"%3"},
            {"wrapperType":"track","kind":"podcast","collectionId":14,"collectionName":"A4","artistName":"A","artworkUrl600":"%4"}
        ]})").arg(art("a1", "jpg"), art("a2", "jpg"), art("a3", "jpg"), art("a4", "jpg")).toUtf8());
        auto chartB = Explore::parseTopChart(QStringLiteral(R"({"feed":{"entry":[
            {"im:name":{"label":"B1"},"im:artist":{"label":"B"},
             "im:image":[{"label":"%1"}],
             "id":{"label":"u","attributes":{"im:id":"21"}}},
            {"im:name":{"label":"B2"},"im:artist":{"label":"B"},
             "im:image":[{"label":"%2"}],
             "id":{"label":"u","attributes":{"im:id":"22"}}},
            {"im:name":{"label":"B3"},"im:artist":{"label":"B"},
             "im:image":[{"label":"%3"}],
             "id":{"label":"u","attributes":{"im:id":"23"}}}
        ]}})").arg(art("b1", "png"), art("b2", "png"), art("b3", "png")).toUtf8());
        const auto lookB = Explore::parseSearch(QStringLiteral(R"({"results":[
            {"wrapperType":"track","kind":"podcast","collectionId":21,"collectionName":"B1","artistName":"B","artworkUrl600":"%1"},
            {"wrapperType":"track","kind":"podcast","collectionId":22,"collectionName":"B2","artistName":"B","artworkUrl600":"%2"},
            {"wrapperType":"track","kind":"podcast","collectionId":23,"collectionName":"B3","artistName":"B","artworkUrl600":"%3"}
        ]})").arg(art("b1", "jpg"), art("b2", "jpg"), art("b3", "jpg")).toUtf8());
        check(chartA.size() == 4 && lookA.size() == 4 && chartB.size() == 3 && lookB.size() == 3,
              "cover probe charts parse");

        int beforeFirst = -1, beforeSecond = -1, afterFirst = -1, afterSecond = -1;
        int abaFirst = -1, abaSecond = -1, abaRevisit = -1;
        if (chartA.size() == 4 && lookA.size() == 4 && chartB.size() == 3 && lookB.size() == 3) {
            {
                QTemporaryDir dir;
                QNetworkAccessManager nam;
                attachCache(nam, dir.filePath(QStringLiteral("http")));
                const int got = fetchAll(nam, tilesOf(chartA));
                beforeFirst = takeHits();
                const auto overwritten = overwriteCovers(chartA, lookA);
                const int got2 = fetchAll(nam, tilesOf(overwritten));
                beforeSecond = takeHits();
                check(got == 4 && got2 == 4 && beforeFirst == 4 && beforeSecond == 4,
                      "before: overwriting the cover refetches every tile on the second visit");
            }
            {
                QTemporaryDir dir;
                QNetworkAccessManager nam;
                attachCache(nam, dir.filePath(QStringLiteral("http")));
                const int got = fetchAll(nam, tilesOf(chartA));
                afterFirst = takeHits();
                auto merged = chartA;
                Explore::mergeLookup(merged, lookA);
                const int got2 = fetchAll(nam, tilesOf(merged));
                afterSecond = takeHits();
                check(got == 4 && got2 == 4 && afterFirst == 4 && afterSecond == 0
                          && tilesOf(merged) == tilesOf(chartA),
                      "after: mergeLookup reuses the chart tiles, second visit is a cache hit");
            }
            {
                QTemporaryDir dir;
                QNetworkAccessManager nam;
                attachCache(nam, dir.filePath(QStringLiteral("http")));
                auto mergedA = chartA, mergedB = chartB;
                Explore::mergeLookup(mergedA, lookA);
                Explore::mergeLookup(mergedB, lookB);
                const int gotA = fetchAll(nam, tilesOf(mergedA));
                abaFirst = takeHits();
                const int gotB = fetchAll(nam, tilesOf(mergedB));
                abaSecond = takeHits();
                const int gotA2 = fetchAll(nam, tilesOf(mergedA));
                abaRevisit = takeHits();
                check(gotA == 4 && gotB == 3 && gotA2 == 4
                          && abaFirst == 4 && abaSecond == 3 && abaRevisit == 0,
                      "region A then B then A: revisit fetches no covers");
            }
        }
        fprintf(stderr,
                "cover cache requests: before A=%d A2=%d; after A=%d A2=%d; A/B/A=%d/%d/%d\n",
                beforeFirst, beforeSecond, afterFirst, afterSecond, abaFirst, abaSecond, abaRevisit);
        server.close();
    }

    check(versionIsNewer(QStringLiteral("v0.2.0"), QStringLiteral("0.1.0")), "0.2.0 is newer than 0.1.0");
    check(versionIsNewer(QStringLiteral("0.1.10"), QStringLiteral("0.1.9")), "0.1.10 is newer than 0.1.9");
    check(versionIsNewer(QStringLiteral("0.2"), QStringLiteral("0.1.9")), "0.2 is newer than 0.1.9");
    check(versionIsNewer(QStringLiteral("1.0.0"), QStringLiteral("0.9.9")), "1.0.0 is newer than 0.9.9");
    check(!versionIsNewer(QStringLiteral("v0.1.0"), QStringLiteral("0.1.0")), "same version is not newer");
    check(!versionIsNewer(QStringLiteral("V0.1.0"), QStringLiteral("0.1.0")), "capital V is the same version");
    check(!versionIsNewer(QStringLiteral("0.1.0"), QStringLiteral("v0.2.0")), "older tag is not newer");
    check(!versionIsNewer(QStringLiteral("0.1.0"), QStringLiteral("0.1.0.0")), "trailing zero is the same version");
    check(!versionIsNewer(QString(), QStringLiteral("0.1.0")), "empty tag is not newer");
    {
        const QByteArray newer = R"({"tag_name":"v0.2.0","html_url":"https://github.com/allandehn/omaear/releases/tag/v0.2.0"})";
        const UpdateOffer offer = parseLatestRelease(newer, 200, QStringLiteral("0.1.0"));
        check(offer.kind == UpdateKind::Available && offer.latest == QStringLiteral("0.2.0"), "release json strips v");
        check(offer.url.endsWith(QStringLiteral("v0.2.0")), "release json keeps html_url");
        const UpdateOffer same = parseLatestRelease(newer, 200, QStringLiteral("0.2.0"));
        check(same.kind == UpdateKind::Current, "matching release is up to date");
        const UpdateOffer ahead = parseLatestRelease(newer, 200, QStringLiteral("0.3.0"));
        check(ahead.kind == UpdateKind::Current, "local build ahead of the release is up to date");
        check(parseLatestRelease(QByteArray("{\"message\":\"Not Found\"}"), 404, QStringLiteral("0.1.0")).kind
                  == UpdateKind::Failed,
              "404 release check fails");
        check(parseLatestRelease(QByteArray("{\"message\":\"rate limit\"}"), 403, QStringLiteral("0.1.0")).kind
                  == UpdateKind::Failed,
              "rate limit release check fails");
        check(parseLatestRelease(QByteArray(), 0, QStringLiteral("0.1.0")).kind == UpdateKind::Failed,
              "offline release check fails");
        check(parseLatestRelease(QByteArray("not-json"), 200, QStringLiteral("0.1.0")).kind == UpdateKind::Failed,
              "bad release json fails");
    }

    {
        // OPML export round-trips through the import parser (escaping included).
        QList<ShowRow> rows;
        ShowRow a; a.feedUrl = QStringLiteral("https://example.com/a.xml?x=1&y=2"); a.title = QStringLiteral("A & <B> \"C\"");
        ShowRow b; b.feedUrl = QStringLiteral("https://example.com/b.rss"); b.title = QStringLiteral("Bé");
        rows << a << b;
        const QByteArray xml = writeOpml(rows);
        QString err;
        check(parseOpml(xml, &err) == QStringList({a.feedUrl, b.feedUrl}), "opml round trip");
        check(xml.contains("version=\"2.0\"") && xml.contains("title=\"A &amp; &lt;B&gt;"), "opml 2.0 title");
        // Optional: a copy of a real library (never the live one).
        const QString libPath = qEnvironmentVariable("OMAEAR_SELFTEST_LIBRARY");
        if (!libPath.isEmpty()) {
            Library lib(libPath);
            const QList<ShowRow> shows = lib.shows();
            QStringList want;
            for (const auto &row : shows) want << row.feedUrl;
            const QStringList got = parseOpml(writeOpml(shows), &err);
            check(!want.isEmpty() && QSet<QString>(got.begin(), got.end()) == QSet<QString>(want.begin(), want.end()),
                  "opml round trip (library copy)");
            fprintf(stderr, "opml library copy: %lld shows, %lld round-tripped\n", (long long)want.size(), (long long)got.size());
        }
    }

    {
        // Pre-rounded artwork detection.
        auto art = [](bool rounded, QColor bg, bool border) {
            QImage img(200, 200, QImage::Format_ARGB32_Premultiplied);
            img.fill(bg);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            QLinearGradient grad(0, 0, 200, 200);
            grad.setColorAt(0, QColor(30, 90, 200)); grad.setColorAt(1, QColor(200, 40, 90));
            const QRectF r = border ? QRectF(30, 30, 140, 140) : QRectF(0, 0, 200, 200);
            if (rounded) p.setBrush(grad), p.setPen(Qt::NoPen), p.drawRoundedRect(r, 20, 20);
            else p.fillRect(r, grad);
            return img;
        };
        check(hasFlatRoundedCorners(art(true, Qt::white, false)), "corners: rounded on white");
        check(hasFlatRoundedCorners(art(true, Qt::black, false)), "corners: rounded on black");
        check(hasFlatRoundedCorners(art(true, Qt::transparent, false)), "corners: rounded on transparent");
        check(!hasFlatRoundedCorners(art(false, Qt::white, false)), "corners: square art");
        check(!hasFlatRoundedCorners(art(false, Qt::white, true)), "corners: white border");
        check(!hasFlatRoundedCorners(art(true, Qt::white, true)), "corners: small rounded inset");
        QImage flat(200, 200, QImage::Format_ARGB32_Premultiplied); flat.fill(Qt::gray);
        check(!hasFlatRoundedCorners(flat), "corners: flat colour");
        check(!hasFlatRoundedCorners(QImage()), "corners: null image");
        // Optional: report which covers in a directory are flagged (a copy, never live).
        const QString coverDir = qEnvironmentVariable("OMAEAR_SELFTEST_COVERS");
        if (!coverDir.isEmpty()) {
            QElapsedTimer t; t.start();
            int n = 0, hits = 0;
            for (const QFileInfo &fi : QDir(coverDir).entryInfoList(QDir::Files)) {
                const QImage img(fi.absoluteFilePath());
                if (img.isNull()) continue;
                ++n;
                const QImage conv = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                if (hasFlatRoundedCorners(conv)) { ++hits; fprintf(stderr, "pre-rounded: %s\n", qPrintable(fi.fileName())); }
            }
            fprintf(stderr, "covers: %d scanned, %d pre-rounded, %.2f ms total (decode + check)\n", n, hits, t.nsecsElapsed() / 1e6);
        }
    }

    {
        // App icons: currentColor, 1.5 stroke, square joins in source; round at runtime.
        const QStringList icons = QDir(QStringLiteral(":/icons")).entryList({QStringLiteral("*-symbolic.svg")});
        check(icons.size() >= 12, "icons: found in qrc");
        for (const QString &name : icons) {
            const QByteArray sq = iconSvg(name, false), rd = iconSvg(name, true);
            const QByteArray what = name.toUtf8();
            check(!sq.contains("#2e3436") && sq.contains("currentColor"), ("icon currentColor: " + what).constData());
            check(!sq.contains("stroke-width") || sq.contains("stroke-width=\"1.5\""), ("icon 1.5 stroke: " + what).constData());
            check(!sq.contains("linejoin=\"round\"") && !rd.contains("linejoin=\"miter\""), ("icon joins: " + what).constData());
            QBuffer buf; buf.setData(rd); QImageReader reader(&buf, "svg"); reader.setScaledSize(QSize(32, 32));
            const QImage img = reader.read();
            int ink = 0;
            for (int y = 0; y < img.height(); ++y) for (int x = 0; x < img.width(); ++x) ink += qAlpha(img.pixel(x, y)) > 0;
            check(ink > 20, ("icon renders: " + what).constData());
        }
        check(iconSvg(QStringLiteral("../x.svg"), false).isEmpty(), "icons: no path escape");
    }

    {
        // AdsWizz / Simplecast AIS: strip campaign query, keep Lavf, leave
        // other hosts (including a Flightcast-style path) unchanged. A local
        // mock server returns a short "plain" body without aw* params and a
        // longer "stitched" body with them. No real network.
        const QUrl ads = QUrl(QStringLiteral(
            "https://pdrl.fm/f3efd0/dts.podtrac.com/redirect.mp3/arttrk.com/p/ST44R/"
            "claritaspod.com/measure/stitcher.simplecastaudio.com/show/episodes/ep/"
            "audio/128/default.mp3?aid=rss_feed&awCollectionId=col&awEpisodeId=ep&feed=dHoohVNH"));
        check(HttpFileBuffer::isAdsWizzAudioUrl(ads), "ads: tracker enclosure is recognised");
        const QUrl adsPlain = HttpFileBuffer::withoutAdsWizzQuery(ads);
        check(adsPlain != ads, "ads: campaign query is dropped");
        check(!QUrlQuery(adsPlain).hasQueryItem(QStringLiteral("awCollectionId"))
                  && !QUrlQuery(adsPlain).hasQueryItem(QStringLiteral("awEpisodeId"))
                  && !QUrlQuery(adsPlain).hasQueryItem(QStringLiteral("aid")),
              "ads: awCollectionId, awEpisodeId and aid are gone");
        check(QUrlQuery(adsPlain).queryItemValue(QStringLiteral("feed")) == QStringLiteral("dHoohVNH"),
              "ads: other query items are kept");
        check(adsPlain.host() == QStringLiteral("pdrl.fm")
                  && adsPlain.path().contains(QStringLiteral("simplecastaudio.com")),
              "ads: tracker prefix and path stay");
        check(HttpFileBuffer::isAdsWizzAudioUrl(adsPlain),
              "ads: path still recognised after the strip");

        const QUrl byQuery(QStringLiteral("https://cdn.example.com/ep.mp3?awCollectionId=x&keep=1"));
        check(HttpFileBuffer::isAdsWizzAudioUrl(byQuery), "ads: awCollectionId alone is recognised");
        check(QUrlQuery(HttpFileBuffer::withoutAdsWizzQuery(byQuery)).queryItemValue(QStringLiteral("keep"))
                  == QStringLiteral("1"),
              "ads: non-campaign query on a plain host is kept");

        const QUrl normal(QStringLiteral("https://cdn.example.com/ep.mp3?keep=1"));
        check(!HttpFileBuffer::isAdsWizzAudioUrl(normal), "ads: ordinary host is not recognised");
        check(HttpFileBuffer::withoutAdsWizzQuery(normal) == normal, "ads: ordinary URL is unchanged");

        const QUrl flight(QStringLiteral("https://m.flightcast.com/listen/episode.mp3?token=1"));
        check(!HttpFileBuffer::isAdsWizzAudioUrl(flight), "ads: Flightcast-style URL is not recognised");
        check(HttpFileBuffer::withoutAdsWizzQuery(flight) == flight,
              "ads: Flightcast-style URL is unchanged");

        struct AudioProbeServer : QTcpServer {
            QByteArray plain = QByteArray(80, 'P');
            QByteArray stitched = QByteArray(160, 'S');
            QByteArray other = QByteArray(40, 'O');
            struct Hit {
                QByteArray ua;
                QString target;
            };
            QList<Hit> hits;
            QHash<QTcpSocket *, QByteArray> buf;
            AudioProbeServer()
            {
                connect(this, &QTcpServer::newConnection, this, [this]() {
                    while (QTcpSocket *s = nextPendingConnection()) {
                        connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                            buf[s] += s->readAll();
                            QByteArray &raw = buf[s];
                            int end = raw.indexOf("\r\n\r\n");
                            int skip = 4;
                            if (end < 0) {
                                end = raw.indexOf("\n\n");
                                skip = 2;
                            }
                            if (end < 0)
                                return;
                            const QByteArray req = raw.left(end);
                            raw.remove(0, end + skip);
                            const QList<QByteArray> lines = req.split('\n');
                            const QString first = QString::fromLatin1(lines.value(0)).trimmed();
                            const QString target = first.section(QLatin1Char(' '), 1, 1);
                            QByteArray ua;
                            for (const QByteArray &line : lines) {
                                const QByteArray low = line.toLower();
                                if (low.startsWith("user-agent:"))
                                    ua = line.mid(line.indexOf(':') + 1).trimmed();
                            }
                            hits.append({ua, target});

                            const QUrl got(QStringLiteral("http://localhost") + target);
                            const bool adsPath = target.contains(QStringLiteral("simplecastaudio.com"))
                                || target.contains(QStringLiteral("/default.mp3"));
                            const QUrlQuery q(got);
                            auto has = [&](const char *k) {
                                const QString key = QLatin1String(k);
                                return q.hasQueryItem(key) || q.hasQueryItem(key.toLower());
                            };
                            const bool campaign = has("awCollectionId") || has("awEpisodeId");

                            QByteArray body;
                            int status = 200;
                            QByteArray ctype = "audio/mpeg";
                            QByteArray loc;
                            if (target.startsWith(QLatin1String("/tracker/"))) {
                                status = 302;
                                ctype = "text/plain";
                                body = "tracker-hop";
                                const QString rest = target.mid(QStringLiteral("/tracker").size());
                                loc = "http://";
                                loc += s->localAddress().toString().toLatin1();
                                loc += ':';
                                loc += QByteArray::number(serverPort());
                                loc += rest.toUtf8();
                            } else if (adsPath) {
                                body = campaign ? stitched : plain;
                            } else {
                                body = other;
                            }

                            QByteArray resp = "HTTP/1.1 ";
                            resp += status == 302 ? "302 Found" : "200 OK";
                            resp += "\r\nContent-Type: ";
                            resp += ctype;
                            if (!loc.isEmpty()) {
                                resp += "\r\nLocation: ";
                                resp += loc;
                            }
                            resp += "\r\nConnection: close\r\nContent-Length: ";
                            resp += QByteArray::number(body.size());
                            resp += "\r\n\r\n";
                            resp += body;
                            s->write(resp);
                            s->flush();
                            s->disconnectFromHost();
                        });
                        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                    }
                });
            }
        };
        AudioProbeServer server;
        check(server.listen(QHostAddress::LocalHost, 0), "ads: probe server listens");
        const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());

        QTemporaryDir cacheHome;
        check(cacheHome.isValid(), "ads: throwaway cache dir");
        const QByteArray oldCache = qgetenv("XDG_CACHE_HOME");
        qputenv("XDG_CACHE_HOME", cacheHome.path().toUtf8());

        auto waitDone = [](HttpFileBuffer *buf, int ms = 5000) {
            if (buf->isComplete() || buf->isFailed())
                return;
            QEventLoop loop;
            QObject::connect(buf, &HttpFileBuffer::completed, &loop, &QEventLoop::quit);
            QObject::connect(buf, &HttpFileBuffer::failed, &loop, &QEventLoop::quit);
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        auto readFinished = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        auto sidecarOf = [](qint64 id) {
            QFile f(HttpFileBuffer::mediaDir() + QStringLiteral("/.%1.ua").arg(id));
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };

        const QByteArray lavf(kAudioGenericUserAgent);

        // AdsWizz-style enclosure behind a tracker hop that answers 302 text/plain
        // (claritaspod). The campaign query must be gone before the first request,
        // so the mock serves the plain body, and the User-Agent stays Lavf.
        {
            server.hits.clear();
            const QUrl enc(origin
                           + QStringLiteral("/tracker/dts.podtrac.com/redirect.mp3/"
                                            "stitcher.simplecastaudio.com/show/episodes/ep/"
                                            "audio/128/default.mp3"
                                            "?aid=rss_feed&awCollectionId=col&awEpisodeId=ep&feed=dHoohVNH"));
            HttpFileBuffer buf(910001, enc);
            buf.start();
            waitDone(&buf);
            const QString path = buf.existingFinishedPath();
            const QByteArray body = readFinished(path);
            check(buf.isComplete() && !buf.isFailed() && body == server.plain,
                  "ads: enclosure is fetched as the plain body");
            check(buf.preferredUserAgent(enc) == lavf, "ads: preferred UA stays generic");
            check(server.hits.size() >= 2, "ads: tracker hop is followed");
            bool allLavf = !server.hits.isEmpty();
            bool sawCampaign = false;
            bool sawFeed = false;
            for (const auto &h : server.hits) {
                if (h.ua != lavf)
                    allLavf = false;
                const QUrl u(QStringLiteral("http://x") + h.target);
                const QUrlQuery q(u);
                if (q.hasQueryItem(QStringLiteral("awCollectionId"))
                    || q.hasQueryItem(QStringLiteral("awEpisodeId"))
                    || q.hasQueryItem(QStringLiteral("aid")))
                    sawCampaign = true;
                if (q.queryItemValue(QStringLiteral("feed")) == QStringLiteral("dHoohVNH"))
                    sawFeed = true;
            }
            check(allLavf, "ads: every hop uses the generic player identity");
            check(!sawCampaign, "ads: campaign query never reaches the host");
            check(sawFeed, "ads: feed= is kept on the request");
            const QByteArray side = sidecarOf(910001);
            // Sidecar is removed after a successful finalize; a mid-download
            // peek is enough: if it is already gone, the finished file is plain.
            if (!side.isEmpty())
                check(side.contains("variant=noaw"), "ads: sidecar records variant noaw");
            Q_UNUSED(side);
        }

        // Ordinary host: URL and query stay as given, UA is still Lavf.
        {
            server.hits.clear();
            const QUrl enc(origin + QStringLiteral("/normal/ep.mp3?keep=1"));
            HttpFileBuffer buf(910002, enc);
            buf.start();
            waitDone(&buf);
            const QByteArray body = readFinished(buf.existingFinishedPath());
            check(buf.isComplete() && body == server.other, "ads: ordinary host downloads");
            check(server.hits.size() == 1 && server.hits.at(0).ua == lavf,
                  "ads: ordinary host uses the generic player identity");
            check(server.hits.at(0).target.contains(QStringLiteral("keep=1")),
                  "ads: ordinary URL is requested unchanged");
        }

        // Flightcast-style path (the host that first needed Lavf): untouched.
        {
            server.hits.clear();
            const QUrl enc(origin + QStringLiteral("/m.flightcast.com/listen/episode.mp3?token=1"));
            check(!HttpFileBuffer::isAdsWizzAudioUrl(enc), "ads: Flightcast path is not AdsWizz");
            HttpFileBuffer buf(910003, enc);
            buf.start();
            waitDone(&buf);
            const QByteArray body = readFinished(buf.existingFinishedPath());
            check(buf.isComplete() && body == server.other, "ads: Flightcast-style download");
            check(server.hits.size() == 1 && server.hits.at(0).ua == lavf,
                  "ads: Flightcast-style host uses the generic player identity");
            check(server.hits.at(0).target.contains(QStringLiteral("token=1")),
                  "ads: Flightcast-style URL is requested unchanged");
        }

        // A .part recorded as variant=default must not be spliced onto a noaw fetch.
        {
            server.hits.clear();
            const QUrl enc(origin
                           + QStringLiteral("/stitcher.simplecastaudio.com/show/episodes/ep/"
                                            "audio/128/default.mp3?awCollectionId=col&awEpisodeId=ep"));
            const qint64 id = 910004;
            const QString part = HttpFileBuffer::mediaDir() + QStringLiteral("/%1.part").arg(id);
            const QString sidePath = HttpFileBuffer::mediaDir() + QStringLiteral("/.%1.ua").arg(id);
            QDir().mkpath(HttpFileBuffer::mediaDir());
            QFile partFile(part);
            check(partFile.open(QIODevice::WriteOnly) && partFile.write(QByteArray(24, 'X')) == 24,
                  "ads: stale stitched .part written");
            partFile.close();
            QFile side(sidePath);
            check(side.open(QIODevice::WriteOnly)
                      && side.write(lavf + "\nvariant=default\n") > 0,
                  "ads: stale default sidecar written");
            side.close();
            HttpFileBuffer buf(id, enc);
            buf.start();
            waitDone(&buf);
            const QByteArray body = readFinished(buf.existingFinishedPath());
            check(buf.isComplete() && body == server.plain,
                  "ads: default .part is not spliced onto a noaw download");
            check(!body.contains('X'), "ads: stale stitched bytes are gone");
        }

        qputenv("XDG_CACHE_HOME", oldCache);
        server.close();
    }

    {
        // PR 2 regression tests: blocked file:// redirect, stalled-socket
        // transfer timeout + Range retry, keepOtherEpisodeId cache prune guard,
        // and GrowingMediaDevice readData wakeup on abort().
        QTemporaryDir cacheHome;
        check(cacheHome.isValid(), "pr2-playback: throwaway cache dir");
        const QByteArray oldCache = qgetenv("XDG_CACHE_HOME");
        qputenv("XDG_CACHE_HOME", cacheHome.path().toUtf8());

        auto waitDone = [](HttpFileBuffer *buf, int ms = 4000) {
            if (buf->isComplete() || buf->isFailed())
                return;
            QEventLoop loop;
            QObject::connect(buf, &HttpFileBuffer::completed, &loop, &QEventLoop::quit);
            QObject::connect(buf, &HttpFileBuffer::failed, &loop, &QEventLoop::quit);
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        auto readFinished = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };

        // 1. Blocked http -> file:// redirect fails immediately instead of hanging.
        {
            QTcpServer srv;
            check(srv.listen(QHostAddress::LocalHost, 0), "pr2-playback: redirect server listens");
            QHash<QTcpSocket *, QByteArray> bufs;
            QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &bufs]() {
                while (QTcpSocket *s = srv.nextPendingConnection()) {
                    QObject::connect(s, &QTcpSocket::readyRead, &srv, [s, &bufs]() {
                        QByteArray &buf = bufs[s];
                        buf += s->readAll();
                        if (!buf.contains("\r\n\r\n") && !buf.contains("\n\n"))
                            return;
                        s->write("HTTP/1.1 302 Found\r\nLocation: file:///etc/passwd\r\n"
                                 "Connection: close\r\nContent-Length: 0\r\n\r\n");
                        s->flush();
                        s->disconnectFromHost();
                    });
                    QObject::connect(s, &QTcpSocket::disconnected, &srv, [s, &bufs]() {
                        bufs.remove(s);
                        s->deleteLater();
                    });
                }
            });
            const QUrl url(QStringLiteral("http://127.0.0.1:%1/redir.mp3").arg(srv.serverPort()));
            HttpFileBuffer buf(920001, url);
            buf.setTransferTimeoutMs(1000);
            buf.setRetryBaseMs(20);
            buf.start();
            waitDone(&buf, 2000);
            check(buf.isFailed() && !buf.isComplete(),
                  "pr2-playback: blocked file:// redirect fails instead of hanging");
            check(buf.errorString().contains(QStringLiteral("redirect"), Qt::CaseInsensitive),
                  "pr2-playback: blocked redirect sets clear error message");
            srv.close();
        }

        // 2. Stalled socket triggers transfer timeout and Range retry to completion.
        {
            QTcpServer srv;
            check(srv.listen(QHostAddress::LocalHost, 0), "pr2-playback: stall server listens");
            QList<QByteArray> requests;
            QList<QTcpSocket *> sockets;
            QHash<QTcpSocket *, QByteArray> bufs;
            QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&]() {
                while (QTcpSocket *s = srv.nextPendingConnection()) {
                    sockets.append(s);
                    QObject::connect(s, &QTcpSocket::readyRead, &srv, [&, s]() {
                        QByteArray &buf = bufs[s];
                        buf += s->readAll();
                        int end = buf.indexOf("\r\n\r\n");
                        if (end < 0)
                            end = buf.indexOf("\n\n");
                        if (end < 0)
                            return;
                        const QByteArray req = buf.left(end);
                        buf.clear();
                        requests.append(req);
                        if (!req.toLower().contains("range: bytes=32-")) {
                            // First attempt: send 32 bytes then stall without closing.
                            QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\n"
                                              "Content-Length: 64\r\n\r\n";
                            resp += QByteArray(32, 'A');
                            s->write(resp);
                            s->flush();
                        } else {
                            // Second attempt: serve the remaining 32 bytes and close.
                            QByteArray resp = "HTTP/1.1 206 Partial Content\r\nContent-Type: audio/mpeg\r\n"
                                              "Content-Range: bytes 32-63/64\r\n"
                                              "Connection: close\r\nContent-Length: 32\r\n\r\n";
                            resp += QByteArray(32, 'B');
                            s->write(resp);
                            s->flush();
                            s->disconnectFromHost();
                        }
                    });
                    QObject::connect(s, &QTcpSocket::disconnected, &srv, [&, s]() {
                        bufs.remove(s);
                        sockets.removeAll(s);
                        s->deleteLater();
                    });
                }
            });
            const QUrl url(QStringLiteral("http://127.0.0.1:%1/stall.mp3").arg(srv.serverPort()));
            HttpFileBuffer buf(920002, url);
            buf.setTransferTimeoutMs(250);
            buf.setRetryBaseMs(50);
            buf.start();
            waitDone(&buf, 4000);
            const QByteArray body = readFinished(buf.existingFinishedPath());
            check(buf.isComplete() && !buf.isFailed(),
                  "pr2-playback: stalled download recovers via transfer timeout and Range retry");
            check(requests.size() == 2 && requests.at(1).toLower().contains("range: bytes=32-"),
                  "pr2-playback: retry requests Range from flushed offset");
            check(body == (QByteArray(32, 'A') + QByteArray(32, 'B')),
                  "pr2-playback: completed file stitches original and retried halves");
            for (QTcpSocket *s : sockets)
                s->close();
            srv.close();
        }

        // 3. start(keepOtherEpisodeId) protects active episode's stale .part from pruning.
        {
            QTcpServer srv;
            check(srv.listen(QHostAddress::LocalHost, 0), "pr2-playback: prune server listens");
            QHash<QTcpSocket *, QByteArray> bufs;
            QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &bufs]() {
                while (QTcpSocket *s = srv.nextPendingConnection()) {
                    QObject::connect(s, &QTcpSocket::readyRead, &srv, [s, &bufs]() {
                        QByteArray &buf = bufs[s];
                        buf += s->readAll();
                        if (!buf.contains("\r\n\r\n") && !buf.contains("\n\n"))
                            return;
                        const QByteArray body(40, 'P');
                        QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\n"
                                          "Connection: close\r\nContent-Length: ";
                        resp += QByteArray::number(body.size());
                        resp += "\r\n\r\n";
                        resp += body;
                        s->write(resp);
                        s->flush();
                        s->disconnectFromHost();
                    });
                    QObject::connect(s, &QTcpSocket::disconnected, &srv, [s, &bufs]() {
                        bufs.remove(s);
                        s->deleteLater();
                    });
                }
            });
            const qint64 activeId = 920003;
            const qint64 nextId = 920004;
            const QString activePart = HttpFileBuffer::mediaDir() + QStringLiteral("/%1.part").arg(activeId);
            {
                QFile f(activePart);
                check(f.open(QIODevice::WriteOnly) && f.write("active-part") == 11,
                      "pr2-playback: active .part created");
                f.flush();
                f.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-48 * 3600),
                              QFileDevice::FileModificationTime);
                f.close();
                check(QFileInfo(activePart).lastModified().toUTC()
                          < QDateTime::currentDateTimeUtc().addSecs(-24 * 3600),
                      "pr2-playback: active .part mtime backdated");
            }
            const QUrl nextUrl(QStringLiteral("http://127.0.0.1:%1/next.mp3").arg(srv.serverPort()));
            HttpFileBuffer prefetch(nextId, nextUrl);
            prefetch.start(activeId);
            waitDone(&prefetch, 2000);
            check(prefetch.isComplete() && QFileInfo::exists(activePart),
                  "pr2-playback: prefetch start(activeId) keeps active stale .part");
            HttpFileBuffer::pruneCache(nextId, 0);
            check(!QFileInfo::exists(activePart),
                  "pr2-playback: pruneCache without activeId removes stale .part");
            srv.close();
        }

        // 4. GrowingMediaDevice::readData() unblocks cleanly when HttpFileBuffer::abort() runs.
        {
            QTcpServer srv;
            check(srv.listen(QHostAddress::LocalHost, 0), "pr2-playback: abort server listens");
            QList<QTcpSocket *> sockets;
            QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &sockets]() {
                while (QTcpSocket *s = srv.nextPendingConnection()) {
                    sockets.append(s);
                    QObject::connect(s, &QTcpSocket::disconnected, &srv, [s, &sockets]() {
                        sockets.removeAll(s);
                        s->deleteLater();
                    });
                }
            });
            const QUrl url(QStringLiteral("http://127.0.0.1:%1/wait.mp3").arg(srv.serverPort()));
            HttpFileBuffer buf(920005, url);
            buf.setTransferTimeoutMs(5000);
            buf.start();
            GrowingMediaDevice *dev = buf.device();
            check(dev != nullptr && dev->open(QIODevice::ReadOnly),
                  "pr2-playback: GrowingMediaDevice opens before headers");
            qint64 readResult = -99;
            QThread *reader = QThread::create([dev, &readResult]() {
                char chunk[64];
                readResult = dev->read(chunk, sizeof(chunk));
            });
            reader->start();
            QThread::msleep(40);
            buf.abort();
            check(reader->wait(1000), "pr2-playback: blocked GrowingMediaDevice reader wakes on abort");
            check(readResult == 0, "pr2-playback: aborted reader returns 0");
            delete reader;
            for (QTcpSocket *s : sockets)
                s->close();
            srv.close();
        }

        // 5. Retry budget resets once a retry request delivers audio bytes (>12 stalls succeed).
        {
            QTcpServer srv;
            check(srv.listen(QHostAddress::LocalHost, 0), "pr2-playback: multi-stall server listens");
            int reqCount = 0;
            QList<QTcpSocket *> sockets;
            QHash<QTcpSocket *, QByteArray> bufs;
            QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&]() {
                while (QTcpSocket *s = srv.nextPendingConnection()) {
                    sockets.append(s);
                    QObject::connect(s, &QTcpSocket::readyRead, &srv, [&, s]() {
                        QByteArray &buf = bufs[s];
                        buf += s->readAll();
                        int end = buf.indexOf("\r\n\r\n");
                        if (end < 0)
                            end = buf.indexOf("\n\n");
                        if (end < 0)
                            return;
                        buf.clear();
                        const int idx = reqCount++;
                        const int total = 56;
                        const int offset = idx * 4;
                        QByteArray resp;
                        if (idx == 0) {
                            resp = "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\n"
                                   "Content-Length: 56\r\n\r\n";
                        } else {
                            resp = QByteArray("HTTP/1.1 206 Partial Content\r\nContent-Type: audio/mpeg\r\n"
                                              "Content-Range: bytes ")
                                + QByteArray::number(offset) + "-55/56\r\nContent-Length: "
                                + QByteArray::number(total - offset) + "\r\n";
                            if (idx == 13)
                                resp += "Connection: close\r\n";
                            resp += "\r\n";
                        }
                        resp += QByteArray(4, static_cast<char>('A' + idx));
                        s->write(resp);
                        s->flush();
                        if (idx == 13)
                            s->disconnectFromHost();
                    });
                    QObject::connect(s, &QTcpSocket::disconnected, &srv, [&, s]() {
                        bufs.remove(s);
                        sockets.removeAll(s);
                        s->deleteLater();
                    });
                }
            });
            const QUrl url(QStringLiteral("http://127.0.0.1:%1/multistall.mp3").arg(srv.serverPort()));
            HttpFileBuffer buf(920006, url);
            buf.setTransferTimeoutMs(80);
            buf.setRetryBaseMs(5);
            buf.start();
            waitDone(&buf, 5000);
            const QByteArray body = readFinished(buf.existingFinishedPath());
            check(buf.isComplete() && !buf.isFailed() && reqCount == 14 && body.size() == 56,
                  "pr2-playback: retry budget resets per stall after audio delivery");
            for (QTcpSocket *s : sockets)
                s->close();
            srv.close();
        }

        qputenv("XDG_CACHE_HOME", oldCache);
    }

    g_fails += runPlayerSelfTest();

    g_fails += runRefreshSelfTest();

    {
        // Episode-list art is a local cache file only. Opening show A used to
        // enqueue every missing cover, and opening show B appended behind that
        // remainder (6 in flight). B then showed only the show cover until a
        // description jump-the-queue download finished. Opening B must drop
        // other shows' queued jobs so its covers start on the next free slot.
        QByteArray jpeg;
        {
            QImage img(8, 8, QImage::Format_RGB32);
            img.fill(Qt::blue);
            QBuffer buf(&jpeg);
            check(buf.open(QIODevice::WriteOnly) && img.save(&buf, "JPEG", 90) && jpeg.size() > 32,
                  "episode-cover jpeg encodes");
        }
        struct HoldCoverServer : QTcpServer {
            QByteArray body;
            QByteArray leftover;
            QStringList paths;
            QList<QTcpSocket *> held;
            void replyTo(QTcpSocket *s)
            {
                QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\n"
                                  "Connection: close\r\nContent-Length: ";
                resp += QByteArray::number(body.size());
                resp += "\r\n\r\n";
                resp += body;
                s->write(resp);
                s->flush();
                s->disconnectFromHost();
            }
            HoldCoverServer()
            {
                connect(this, &QTcpServer::newConnection, this, [this]() {
                    while (QTcpSocket *s = nextPendingConnection()) {
                        connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                            leftover += s->readAll();
                            const int end = leftover.indexOf("\r\n\r\n") >= 0
                                ? leftover.indexOf("\r\n\r\n")
                                : leftover.indexOf("\n\n");
                            if (end < 0)
                                return;
                            const QByteArray req = leftover;
                            leftover.clear();
                            const QString first = QString::fromLatin1(req.split('\n').value(0)).trimmed();
                            paths << first.section(QLatin1Char(' '), 1, 1);
                            held.append(s);
                        });
                        connect(s, &QTcpSocket::disconnected, this, [this, s]() {
                            held.removeAll(s);
                            s->deleteLater();
                        });
                    }
                });
            }
        };
        HoldCoverServer server;
        server.body = jpeg;
        check(server.listen(QHostAddress::LocalHost, 0), "episode-cover server listens");
        const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());

        check(library.isOpen(), "episode-cover library still open");
        {
            QSettings settings(Library::settingsPath(), QSettings::IniFormat);
            settings.setValue(QStringLiteral("refresh/lastSuccessMs"),
                              QDateTime::currentMSecsSinceEpoch());
            settings.sync();
        }

        auto makeShow = [&](const QString &feed, const QString &title, const QString &prefix, int count) {
            ParsedShow show;
            show.title = title;
            show.author = QStringLiteral("Test");
            // Empty imageUrl is bound as NULL and fails the NOT NULL column.
            show.imageUrl = origin + QLatin1Char('/') + prefix + QStringLiteral("-show.jpg");
            for (int i = 1; i <= count; ++i) {
                ParsedEpisode ep;
                ep.guid = QStringLiteral("ep-cover-%1-%2").arg(prefix).arg(i);
                ep.title = title + QLatin1Char(' ') + QString::number(i);
                ep.audioUrl = origin + QLatin1Char('/') + prefix + QString::number(i) + QStringLiteral(".mp3");
                ep.imageUrl = origin + QLatin1Char('/') + prefix + QString::number(i) + QStringLiteral(".jpg");
                ep.published = 1700000000 + i;
                show.episodes.append(ep);
            }
            return library.upsertShow(feed, show);
        };
        const qint64 showA = makeShow(QStringLiteral("https://example.test/show-a.xml"),
                                      QStringLiteral("Show A"), QStringLiteral("a"), 10);
        const qint64 showB = makeShow(QStringLiteral("https://example.test/show-b.xml"),
                                      QStringLiteral("Show B"), QStringLiteral("b"), 3);
        check(showA != 0 && showB != 0 && library.episodes(showA).size() == 10
                  && library.episodes(showB).size() == 3,
              "episode-cover shows stored");

        Backend backend(library);
        // Drain the constructor's launch singleShot without starting a refresh.
        QCoreApplication::processEvents();

        auto waitUntil = [](const std::function<bool()> &ready, int ms) {
            QElapsedTimer t;
            t.start();
            while (!ready() && t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(5);
            }
            return ready();
        };

        auto requestAll = [&](qint64 showId) {
            for (const auto &row : library.episodes(showId))
                backend.requestEpisodeCover(row.id);
        };
        backend.openShow(showA);
        waitUntil([]() { return false; }, 300);
        check(server.paths.isEmpty(), "opening show A does not bulk-queue its episode covers");
        // The rows ask for their art as they are realized.
        requestAll(showA);
        check(waitUntil([&]() { return server.held.size() >= 3; }, 2000),
              "realized show A rows fill the 3 cover-download slots");
        check(server.paths.size() == 3, "only 3 show A covers start at first");
        const bool firstWaveIsA = std::all_of(server.paths.cbegin(), server.paths.cend(),
                                              [](const QString &p) { return p.startsWith(QLatin1String("/a")); });
        check(firstWaveIsA, "first wave is show A");

        backend.openShow(showB);
        requestAll(showB);
        QCoreApplication::processEvents();
        check(server.paths.size() == 3 && server.held.size() == 3,
              "opening show B leaves in-flight show A downloads running");

        // Free one slot. The next request must be show B, not the rest of A.
        check(!server.held.isEmpty(), "a held show A connection can be released");
        if (!server.held.isEmpty())
            server.replyTo(server.held.first());
        const bool startedB = waitUntil([&]() {
            for (const QString &p : server.paths) {
                if (p.startsWith(QLatin1String("/b")))
                    return true;
            }
            return false;
        }, 2000);
        check(startedB, "opening show B starts its covers on the next free slot");
        QStringList after;
        for (int i = 3; i < server.paths.size(); ++i)
            after << server.paths.at(i);
        const bool noMoreABeforeB = after.isEmpty()
            || after.at(0).startsWith(QLatin1String("/b"));
        check(noMoreABeforeB, "show B is not queued behind the rest of show A");

        const auto held = server.held;
        for (QTcpSocket *s : held)
            server.replyTo(s);
        waitUntil([&]() { return server.held.isEmpty(); }, 2000);

        // Back to show A (a kept page): opening B dropped A's queued covers,
        // and the rows ask again when the page is shown.
        qint64 droppedA = 0;
        for (const auto &row : library.episodes(showA)) {
            if (row.imagePath.isEmpty() && !backend.episodeCoverPending(row.id)) {
                droppedA = row.id;
                break;
            }
        }
        check(droppedA != 0, "opening show B dropped some queued show A covers");
        backend.openShow(showA);
        requestAll(showA);
        check(droppedA != 0 && backend.episodeCoverPending(droppedA),
              "returning to show A requests its dropped covers again");
        const auto heldAgain = server.held;
        for (QTcpSocket *s : heldAgain)
            server.replyTo(s);
        waitUntil([&]() { return server.held.isEmpty() && !backend.episodeCoverPending(droppedA); }, 4000);
        server.close();
    }

    {
        // Ctrl+click force-reload must keep the current show and episode covers
        // on disk (and in image_path) until a new file is written, then swap.
        // A failed fetch leaves the old cover in place.
        QByteArray oldJpeg;
        QByteArray newJpeg;
        {
            QImage img(8, 8, QImage::Format_RGB32);
            img.fill(Qt::darkGreen);
            QBuffer buf(&oldJpeg);
            check(buf.open(QIODevice::WriteOnly) && img.save(&buf, "JPEG", 90) && oldJpeg.size() > 32,
                  "force-keep: old jpeg encodes");
        }
        {
            QImage img(8, 8, QImage::Format_RGB32);
            img.fill(Qt::magenta);
            QBuffer buf(&newJpeg);
            check(buf.open(QIODevice::WriteOnly) && img.save(&buf, "JPEG", 90) && newJpeg.size() > 32
                      && newJpeg != oldJpeg,
                  "force-keep: new jpeg encodes");
        }

        struct HoldCoverServer : QTcpServer {
            QByteArray body;
            QByteArray leftover;
            QStringList paths;
            QList<QTcpSocket *> held;
            int status = 200;
            void replyTo(QTcpSocket *s)
            {
                QByteArray resp = "HTTP/1.1 ";
                if (status == 200) {
                    resp += "200 OK\r\nContent-Type: image/jpeg\r\n"
                            "Connection: close\r\nContent-Length: ";
                    resp += QByteArray::number(body.size());
                    resp += "\r\n\r\n";
                    resp += body;
                } else {
                    resp += "500 Internal Server Error\r\nContent-Type: text/plain\r\n"
                            "Connection: close\r\nContent-Length: 4\r\n\r\nfail";
                }
                s->write(resp);
                s->flush();
                s->disconnectFromHost();
            }
            HoldCoverServer()
            {
                connect(this, &QTcpServer::newConnection, this, [this]() {
                    while (QTcpSocket *s = nextPendingConnection()) {
                        connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                            leftover += s->readAll();
                            const int end = leftover.indexOf("\r\n\r\n") >= 0
                                ? leftover.indexOf("\r\n\r\n")
                                : leftover.indexOf("\n\n");
                            if (end < 0)
                                return;
                            const QByteArray req = leftover;
                            leftover.clear();
                            const QString first = QString::fromLatin1(req.split('\n').value(0)).trimmed();
                            paths << first.section(QLatin1Char(' '), 1, 1);
                            held.append(s);
                        });
                        connect(s, &QTcpSocket::disconnected, this, [this, s]() {
                            held.removeAll(s);
                            s->deleteLater();
                        });
                    }
                });
            }
        };

        QTemporaryDir dir;
        check(dir.isValid(), "force-keep: temp dir");
        Library library(dir.filePath(QStringLiteral("library.db")));
        check(library.isOpen(), "force-keep: open library");

        HoldCoverServer server;
        server.body = newJpeg;
        check(server.listen(QHostAddress::LocalHost, 0), "force-keep: server listens");
        const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        const QString coverUrl = origin + QStringLiteral("/cover.jpg");
        const QString epUrl = origin + QStringLiteral("/ep.jpg");

        ParsedShow show;
        show.title = QStringLiteral("Force Keep");
        show.author = QStringLiteral("Test");
        show.imageUrl = coverUrl;
        ParsedEpisode ep;
        ep.guid = QStringLiteral("force-keep-ep");
        ep.title = QStringLiteral("Episode");
        ep.audioUrl = QStringLiteral("https://example.test/force-keep.mp3");
        ep.imageUrl = epUrl;
        ep.published = 1700000000;
        show.episodes.append(ep);
        // Art never fetched: a force refresh must leave it on demand.
        ParsedEpisode ep2 = ep;
        ep2.guid = QStringLiteral("force-keep-ep-uncached");
        ep2.audioUrl = QStringLiteral("https://example.test/force-keep-2.mp3");
        ep2.imageUrl = origin + QStringLiteral("/ep2.jpg");
        ep2.published = 1600000000;
        show.episodes.append(ep2);
        // Feed URL is not on the hold server, so a force refresh of the feed
        // fails on its own and cannot clear image_path via upsertShow.
        const qint64 showId = library.upsertShow(QStringLiteral("http://127.0.0.1:1/no-feed.xml"), show);
        check(showId != 0, "force-keep: insert show");
        qint64 epId = 0, ep2Id = 0;
        for (const auto &row : library.episodes(showId))
            (row.guid == ep2.guid ? ep2Id : epId) = row.id;
        check(epId != 0, "force-keep: episode stored");

        const QString showCover = dir.filePath(QStringLiteral("old-show.jpg"));
        const QString epCover = dir.filePath(QStringLiteral("old-ep.jpg"));
        {
            QFile f(showCover);
            check(f.open(QIODevice::WriteOnly) && f.write(oldJpeg) == oldJpeg.size(),
                  "force-keep: write show cover");
        }
        {
            QFile f(epCover);
            check(f.open(QIODevice::WriteOnly) && f.write(oldJpeg) == oldJpeg.size(),
                  "force-keep: write episode cover");
        }
        library.setShowImage(showId, coverUrl, showCover);
        library.setEpisodeImage(epId, epUrl, epCover);

        {
            QSettings settings(Library::settingsPath(), QSettings::IniFormat);
            settings.setValue(QStringLiteral("refresh/lastSuccessMs"),
                              QDateTime::currentMSecsSinceEpoch());
            settings.sync();
        }

        auto waitUntil = [](const std::function<bool()> &ready, int ms) {
            QElapsedTimer t;
            t.start();
            while (!ready() && t.elapsed() < ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(5);
            }
            return ready();
        };

        auto readFile = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };

        {
            Backend backend(library);
            QCoreApplication::processEvents();
            const QString shownBefore = backend.coverForShow(showId);
            check(!shownBefore.isEmpty(), "force-keep: cover is shown before reload");

            backend.refreshAll(true);
            // The clear used to happen synchronously, before any reply. The
            // current path and file must still be in place while the fetch is
            // in flight, and coverForShow must still point at that file.
            check(library.showImage(showId) == showCover, "force-keep: show path kept mid-flight");
            check(QFileInfo::exists(showCover), "force-keep: show file kept mid-flight");
            check(library.episode(epId).imagePath == epCover, "force-keep: episode path kept mid-flight");
            check(QFileInfo::exists(epCover), "force-keep: episode file kept mid-flight");
            check(backend.coverForShow(showId) == shownBefore, "force-keep: shown cover unchanged mid-flight");
            check(ep2Id != 0 && !backend.episodeCoverPending(ep2Id),
                  "force-keep: force refresh does not queue an uncached episode cover");
            check(backend.episodeCoverPending(epId), "force-keep: force refresh re-checks an on-disk episode cover");

            check(waitUntil([&]() { return server.held.size() >= 2; }, 2000),
                  "force-keep: show and episode cover fetches are in flight");
            check(library.showImage(showId) == showCover && QFileInfo::exists(showCover),
                  "force-keep: show cover still kept while held");
            check(library.episode(epId).imagePath == epCover && QFileInfo::exists(epCover),
                  "force-keep: episode cover still kept while held");

            const auto held = server.held;
            for (QTcpSocket *s : held)
                server.replyTo(s);

            const bool swapped = waitUntil([&]() {
                const QString showPath = library.showImage(showId);
                const QString epPath = library.episode(epId).imagePath;
                return showPath != showCover && !showPath.isEmpty() && QFileInfo::exists(showPath)
                    && epPath != epCover && !epPath.isEmpty() && QFileInfo::exists(epPath);
            }, 4000);
            check(swapped, "force-keep: new covers swap in once ready");
            const QString newShowPath = library.showImage(showId);
            const QString newEpPath = library.episode(epId).imagePath;
            check(!QFileInfo::exists(showCover), "force-keep: old show file removed after swap");
            check(!QFileInfo::exists(epCover), "force-keep: old episode file removed after swap");
            check(readFile(newShowPath) == newJpeg, "force-keep: new show file has fetched bytes");
            check(readFile(newEpPath) == newJpeg, "force-keep: new episode file has fetched bytes");
            check(backend.coverForShow(showId) != shownBefore && !backend.coverForShow(showId).isEmpty(),
                  "force-keep: shown cover updates after swap");
            {
                CoverCache covers;
                const QString shown = backend.coverForShow(showId);
                check(covers.ready(shown, kCoverTileSide) && covers.ready(shown, kCoverRowSide),
                      "force-keep: swapped cover is prewarmed (no empty first frame)");
            }

            // A second force refresh of the same bytes must not change the
            // path or the shown source (no reload, no blink).
            const QString keptShowPath = library.showImage(showId);
            const QString keptEpPath = library.episode(epId).imagePath;
            const QString keptShown = backend.coverForShow(showId);
            server.paths.clear();
            server.body = newJpeg;
            backend.refreshAll(true);
            check(library.showImage(showId) == keptShowPath && QFileInfo::exists(keptShowPath),
                  "force-keep: unchanged art keeps path mid-flight");
            check(library.episode(epId).imagePath == keptEpPath && QFileInfo::exists(keptEpPath),
                  "force-keep: unchanged episode art keeps path mid-flight");
            check(waitUntil([&]() { return server.held.size() >= 2; }, 2000),
                  "force-keep: unchanged-art fetches are in flight");
            {
                const auto heldSame = server.held;
                for (QTcpSocket *s : heldSame)
                    server.replyTo(s);
            }
            check(waitUntil([&]() { return server.held.isEmpty(); }, 2000),
                  "force-keep: unchanged-art replies finished");
            QCoreApplication::processEvents();
            QThread::msleep(20);
            QCoreApplication::processEvents();
            check(library.showImage(showId) == keptShowPath && QFileInfo::exists(keptShowPath)
                      && readFile(keptShowPath) == newJpeg,
                  "force-keep: identical bytes keep the show cover path");
            check(library.episode(epId).imagePath == keptEpPath && QFileInfo::exists(keptEpPath)
                      && readFile(keptEpPath) == newJpeg,
                  "force-keep: identical bytes keep the episode cover path");
            check(backend.coverForShow(showId) == keptShown,
                  "force-keep: identical bytes do not reload the shown cover");

            QByteArray thirdJpeg;
            {
                QImage img(8, 8, QImage::Format_RGB32);
                img.fill(Qt::cyan);
                QBuffer buf(&thirdJpeg);
                check(buf.open(QIODevice::WriteOnly) && img.save(&buf, "JPEG", 90)
                          && thirdJpeg.size() > 32 && thirdJpeg != newJpeg,
                      "force-keep: third jpeg encodes");
            }
            server.paths.clear();
            server.body = thirdJpeg;
            backend.refreshAll(true);
            check(waitUntil([&]() { return server.held.size() >= 2; }, 2000),
                  "force-keep: changed-art fetches are in flight");
            {
                const auto heldChanged = server.held;
                for (QTcpSocket *s : heldChanged)
                    server.replyTo(s);
            }
            const bool swappedAgain = waitUntil([&]() {
                const QString showPath = library.showImage(showId);
                const QString epPath = library.episode(epId).imagePath;
                return showPath != keptShowPath && !showPath.isEmpty() && QFileInfo::exists(showPath)
                    && epPath != keptEpPath && !epPath.isEmpty() && QFileInfo::exists(epPath);
            }, 4000);
            check(swappedAgain, "force-keep: changed art swaps to a new path");
            check(!QFileInfo::exists(keptShowPath), "force-keep: previous show file removed after changed swap");
            check(!QFileInfo::exists(keptEpPath), "force-keep: previous episode file removed after changed swap");
            check(readFile(library.showImage(showId)) == thirdJpeg,
                  "force-keep: changed show file has new bytes");
            check(readFile(library.episode(epId).imagePath) == thirdJpeg,
                  "force-keep: changed episode file has new bytes");
            check(backend.coverForShow(showId) != keptShown && !backend.coverForShow(showId).isEmpty(),
                  "force-keep: shown cover updates after changed swap");
            {
                CoverCache covers;
                const QString shown = backend.coverForShow(showId);
                check(covers.ready(shown, kCoverTileSide) && covers.ready(shown, kCoverRowSide),
                      "force-keep: changed cover is prewarmed before the swap (no empty frame)");
            }

            // Restore the old files under new names so the failure case starts
            // from a present cover again.
            {
                QFile f(showCover);
                check(f.open(QIODevice::WriteOnly) && f.write(oldJpeg) == oldJpeg.size(),
                      "force-keep: restore show cover for fail case");
            }
            {
                QFile f(epCover);
                check(f.open(QIODevice::WriteOnly) && f.write(oldJpeg) == oldJpeg.size(),
                      "force-keep: restore episode cover for fail case");
            }
            library.setShowImage(showId, coverUrl, showCover);
            library.setEpisodeImage(epId, epUrl, epCover);
        }

        // A second Backend so generations and in-flight sets start clean.
        {
            server.paths.clear();
            server.status = 500;
            Backend backend(library);
            QCoreApplication::processEvents();
            backend.refreshAll(true);
            check(library.showImage(showId) == showCover && QFileInfo::exists(showCover),
                  "force-keep: show path kept when fail fetch starts");
            check(library.episode(epId).imagePath == epCover && QFileInfo::exists(epCover),
                  "force-keep: episode path kept when fail fetch starts");
            check(waitUntil([&]() { return server.held.size() >= 2; }, 2000),
                  "force-keep: failing show and episode cover fetches are in flight");
            const auto held = server.held;
            for (QTcpSocket *s : held)
                server.replyTo(s);
            check(waitUntil([&]() { return server.held.isEmpty(); }, 2000),
                  "force-keep: failing replies finished");
            // Give the finished handlers a moment after the sockets drop.
            QCoreApplication::processEvents();
            QThread::msleep(20);
            QCoreApplication::processEvents();
            check(library.showImage(showId) == showCover && QFileInfo::exists(showCover)
                      && readFile(showCover) == oldJpeg,
                  "force-keep: failed fetch keeps the old show cover");
            check(library.episode(epId).imagePath == epCover && QFileInfo::exists(epCover)
                      && readFile(epCover) == oldJpeg,
                  "force-keep: failed fetch keeps the old episode cover");
            check(!backend.coverForShow(showId).isEmpty(),
                  "force-keep: shown cover stays after a failed fetch");
        }

        server.close();
    }

    {
        // PR 1 regression tests: SQLite NOT NULL guards, removeShow queue sync,
        // flushShelf keeping Episode Details open, LibrarySearch literal '<',
        // remote file:// URL rejection, and D-Bus null safety.
        QTemporaryDir dir;
        check(dir.isValid(), "pr1-safety: temp dir");
        Library safetyLib(dir.filePath(QStringLiteral("library.db")));
        check(safetyLib.isOpen(), "pr1-safety: open library");

        // 1. SQLite NOT NULL guards: null QString author/imageUrl + clear update cache.
        ParsedShow nullFields;
        nullFields.title = QStringLiteral("No Author Or Art");
        // author and imageUrl stay default-constructed (null QString)
        ParsedEpisode nullEp;
        nullEp.guid = QStringLiteral("null-fields-ep1");
        nullEp.title = QStringLiteral("First Episode");
        nullEp.audioUrl = QStringLiteral("https://example.test/null-1.mp3");
        nullEp.description = QStringLiteral("Price < $10 and use <code> for speed");
        nullEp.published = 1700000100;
        nullFields.episodes.append(nullEp);
        const qint64 nullShowId = safetyLib.upsertShow(QStringLiteral("https://example.test/null.xml"), nullFields);
        check(nullShowId > 0, "pr1-safety: upsertShow inserts show with null author and imageUrl");
        const qint64 nullShowAgain = safetyLib.upsertShow(QStringLiteral("https://example.test/null.xml"), nullFields);
        check(nullShowAgain == nullShowId, "pr1-safety: upsertShow updates show with null author and imageUrl");

        safetyLib.setUpdateCache(QStringLiteral("available"), QStringLiteral("9.9.9"),
                                 QStringLiteral("https://example.test/rel"), 12345);
        check(safetyLib.updateResult() == QStringLiteral("available"), "pr1-safety: update cache set");
        safetyLib.setUpdateCache(QString(), QString(), QString(), 0);
        check(safetyLib.updateResult().isEmpty() && safetyLib.updateCheckedAt() == 0,
              "pr1-safety: clearing update cache with null result persists empty string");

        // 2. Remote file:// URL rejection vs local file:// feed preservation.
        const QByteArray fileSchemeRss = R"(<?xml version="1.0"?>
<rss version="2.0" xmlns:itunes="http://www.itunes.com/dtds/podcast-1.0.dtd">
<channel>
  <title>Local Ref Test</title>
  <itunes:image href="file:///etc/passwd"/>
  <image><url>file:///etc/passwd</url></image>
  <item>
    <title>Bad Audio</title>
    <guid>bad-audio</guid>
    <enclosure url="file:///etc/passwd.mp3" type="audio/mpeg"/>
  </item>
</channel>
</rss>)";
        QString parseErr;
        const auto remoteParsed = parseFeed(fileSchemeRss, QUrl(QStringLiteral("https://example.test/feed.xml")), &parseErr);
        check(remoteParsed.has_value(), "pr1-safety: remote feed with file:// refs still parses channel");
        if (remoteParsed) {
            check(remoteParsed->imageUrl.isEmpty(), "pr1-safety: remote feed rejects file:// show image");
            check(remoteParsed->episodes.isEmpty(), "pr1-safety: remote feed rejects file:// audio enclosure");
        }
        const auto localParsed = parseFeed(fileSchemeRss, QUrl::fromLocalFile(QStringLiteral("/tmp/feed.xml")), &parseErr);
        check(localParsed.has_value() && localParsed->imageUrl == QStringLiteral("file:///etc/passwd")
                  && localParsed->episodes.size() == 1,
              "pr1-safety: local file:// feed preserves file:// refs (nav-feeds)");

        // 3. LibrarySearch literal '<' preservation & plainFromHtml tag heuristic.
        check(LibrarySearch::plainFromHtml(QStringLiteral("price < $10, fast")) == QStringLiteral("price < $10, fast"),
              "pr1-safety: plainFromHtml preserves literal '<'");
        check(LibrarySearch::plainFromHtml(QStringLiteral("a < 5 and b > 2")) == QStringLiteral("a < 5 and b > 2"),
              "pr1-safety: plainFromHtml preserves '< ... >' inequality");
        check(LibrarySearch::plainFromHtml(QStringLiteral("<p>Hello</p><br><b>world</b>")) == QStringLiteral("Hello world"),
              "pr1-safety: plainFromHtml still strips real HTML tags");
        {
            LibrarySearch search(safetyLib);
            search.setQuery(QStringLiteral("speed"));
            QElapsedTimer t;
            t.start();
            while (search.rowCount() == 0 && t.elapsed() < 1000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            check(search.rowCount() == 1, "pr1-safety: search matches text after literal '<'");
            if (search.rowCount() == 1) {
                const QString snippet = search.data(search.index(0), LibrarySearch::SnippetHtmlRole).toString();
                check(snippet.contains(QStringLiteral("&lt;")) && snippet.contains(QStringLiteral("speed")),
                      "pr1-safety: search snippet preserves '<' and highlights match");
            }
        }

        // 4. Backend tests: removeShow updates queue, flushShelf keeps openEpisode,
        // downloadCover rejects file://, and D-Bus null-safe calls do not crash.
        {
            QSettings settings(Library::settingsPath(), QSettings::IniFormat);
            settings.setValue(QStringLiteral("refresh/lastSuccessMs"),
                              QDateTime::currentMSecsSinceEpoch());
            settings.sync();
        }
        struct FeedUpdateServer : QTcpServer {
            QByteArray body;
            QHash<QTcpSocket *, QByteArray> bufs;
            FeedUpdateServer()
            {
                connect(this, &QTcpServer::newConnection, this, [this]() {
                    while (QTcpSocket *s = nextPendingConnection()) {
                        connect(s, &QTcpSocket::readyRead, this, [this, s]() {
                            QByteArray &buf = bufs[s];
                            buf += s->readAll();
                            if (!buf.contains("\r\n\r\n") && !buf.contains("\n\n"))
                                return;
                            QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n"
                                              "Connection: close\r\nContent-Length: ";
                            resp += QByteArray::number(body.size());
                            resp += "\r\n\r\n";
                            resp += body;
                            s->write(resp);
                            s->flush();
                            s->disconnectFromHost();
                        });
                        connect(s, &QTcpSocket::disconnected, this, [this, s]() {
                            bufs.remove(s);
                            s->deleteLater();
                        });
                    }
                });
            }
        };
        FeedUpdateServer feedServer;
        check(feedServer.listen(QHostAddress::LocalHost, 0), "pr1-safety: feed server listens");
        const QString feedUrl = QStringLiteral("http://127.0.0.1:%1/feed.xml").arg(feedServer.serverPort());
        const auto makeRss = [](bool twoEpisodes) {
            QByteArray xml = R"(<?xml version="1.0"?><rss version="2.0"><channel><title>Open Ep Show</title>)"
                             R"(<item><title>Ep One</title><guid>ep-1</guid><pubDate>Mon, 01 Nov 2026 10:00:00 +0000</pubDate>)"
                             R"(<enclosure url="https://example.test/1.mp3" type="audio/mpeg"/></item>)";
            if (twoEpisodes) {
                xml += R"(<item><title>Ep Two</title><guid>ep-2</guid><pubDate>Tue, 02 Nov 2026 10:00:00 +0000</pubDate>)"
                       R"(<enclosure url="https://example.test/2.mp3" type="audio/mpeg"/></item>)";
            }
            xml += "</channel></rss>";
            return xml;
        };
        const auto initialParsed = parseFeed(makeRss(false), QUrl(feedUrl), &parseErr);
        check(initialParsed.has_value(), "pr1-safety: initial rss parses");
        const qint64 openShowId = safetyLib.upsertShow(feedUrl, *initialParsed);
        const auto openShowEps = safetyLib.episodes(openShowId);
        check(openShowId > 0 && openShowEps.size() == 1, "pr1-safety: initial open-show stored");
        const qint64 openEpId = openShowEps.first().id;

        // Also create a real >=32 byte local file to verify file:// cover URLs are not read.
        const QString secretFile = dir.filePath(QStringLiteral("local-secret.bin"));
        {
            QFile sf(secretFile);
            check(sf.open(QIODevice::WriteOnly)
                      && sf.write("0123456789abcdef0123456789abcdef0123456789abcdef") > 32,
                  "pr1-safety: local secret file created");
        }
        ParsedShow fileCoverShow;
        fileCoverShow.title = QStringLiteral("File Cover Show");
        fileCoverShow.imageUrl = QUrl::fromLocalFile(secretFile).toString();
        const qint64 fileCoverShowId = safetyLib.upsertShow(QStringLiteral("https://example.test/filecover.xml"), fileCoverShow);

        Backend safetyBackend(safetyLib);
        QCoreApplication::processEvents();
        // Exercise D-Bus-guarded controls (safe even with no session bus / player).
        safetyBackend.setVolume(0.5);
        safetyBackend.toggleMono();
        safetyBackend.setRate(1.25);
        safetyBackend.stopPlayback();
        check(true, "pr1-safety: D-Bus-guarded controls survive without player service");

        // file:// cover URL is rejected even if stored in DB directly.
        safetyBackend.openShow(fileCoverShowId);
        QCoreApplication::processEvents();
        check(safetyLib.showImage(fileCoverShowId).isEmpty(), "pr1-safety: downloadCover refuses file:// imageUrl");

        // flushShelf keeps openEpisode open when open show receives a new episode.
        feedServer.body = makeRss(true);
        safetyBackend.openShow(openShowId);
        safetyBackend.openEpisode(openEpId);
        check(safetyBackend.openEpisodeId() == openEpId, "pr1-safety: episode opened before refresh");
        safetyBackend.refreshOpenShow(false);
        auto *openEpModel = qobject_cast<EpisodeModel *>(safetyBackend.episodesFor(openShowId));
        check(openEpModel != nullptr, "pr1-safety: open episode model exists");
        {
            QElapsedTimer t;
            t.start();
            while ((safetyBackend.busy() || safetyLib.episodes(openShowId).size() < 2
                    || (openEpModel && openEpModel->rowCount() < 2)) && t.elapsed() < 3000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
        }
        check(safetyLib.episodes(openShowId).size() == 2, "pr1-safety: refresh added second episode");
        check(openEpModel && openEpModel->rowCount() == 2, "pr1-safety: flushShelf updated open episode model");
        check(safetyBackend.openEpisodeId() == openEpId,
              "pr1-safety: flushShelf kept Episode Details open during refresh");

        // removeShow updates queueCount and queueModel.
        const auto nullEps = safetyLib.episodes(nullShowId);
        check(nullEps.size() == 1, "pr1-safety: nullShow episode available");
        safetyBackend.addToQueue(nullEps.first().id);
        check(safetyBackend.queueCount() == 1 && safetyBackend.queueModel()->rowCount() == 1,
              "pr1-safety: episode queued before removeShow");
        safetyBackend.removeShow(nullShowId);
        check(safetyBackend.queueCount() == 0 && safetyBackend.queueModel()->rowCount() == 0,
              "pr1-safety: removeShow clears deleted show episodes from queue");

        feedServer.close();
    }

    {
        // SQLite tuning: covering indexes, MATERIALIZED shows() query, targeted lookups,
        // single-JOIN queue(), EXISTS dequeuePlayed(), single reloadShows on markPlayed,
        // zero libraryChanged on 304 refresh, and batched removeAllShows().
        QTemporaryDir tuneDir;
        check(tuneDir.isValid(), "sqlite-tuning: temp dir");
        const QString tuneDbPath = tuneDir.filePath(QStringLiteral("tuning.db"));
        const QString showCover = tuneDir.filePath(QStringLiteral("show1.png"));
        {
            QImage img(16, 16, QImage::Format_ARGB32);
            img.fill(Qt::red);
            check(img.save(showCover, "PNG"), "sqlite-tuning: dummy show cover saved");
        }
        const QString epCover = tuneDir.filePath(QStringLiteral("ep1.png"));
        {
            QImage img(16, 16, QImage::Format_ARGB32);
            img.fill(Qt::blue);
            check(img.save(epCover, "PNG"), "sqlite-tuning: dummy episode cover saved");
        }

        Library tuneLib(tuneDbPath);
        check(tuneLib.isOpen(), "sqlite-tuning: library opens");

        auto makeEp = [](const QString &guid, const QString &title, qint64 pub) {
            ParsedEpisode e;
            e.guid = guid;
            e.title = title;
            e.audioUrl = QStringLiteral("https://example.test/%1.mp3").arg(guid);
            e.published = pub;
            return e;
        };

        FeedFetchMeta recentBackoff;
        recentBackoff.now = QDateTime::currentSecsSinceEpoch() - 60;
        recentBackoff.full = true;

        ParsedShow s1;
        s1.title = QStringLiteral("Alpha");
        s1.episodes = {makeEp("a1", "A1", 1000), makeEp("a2", "A2", 2000)};
        const qint64 id1 = tuneLib.upsertShow(QStringLiteral("https://example.test/a.xml"), s1, &recentBackoff);
        tuneLib.setShowImage(id1, QStringLiteral("https://example.test/a.png"), showCover);

        ParsedShow s2;
        s2.title = QStringLiteral("Beta");
        s2.episodes = {makeEp("b1", "B1", 3000)};
        const qint64 id2 = tuneLib.upsertShow(QStringLiteral("https://example.test/b.xml"), s2, &recentBackoff);

        ParsedShow s3;
        s3.title = QStringLiteral("Gamma");
        s3.episodes = {makeEp("g1", "G1", 5000)};
        const qint64 id3 = tuneLib.upsertShow(QStringLiteral("https://example.test/g.xml"), s3, &recentBackoff);
        const qint64 g1Id = tuneLib.episodes(id3).first().id;
        tuneLib.setEpisodeImage(g1Id, QStringLiteral("https://example.test/g1.png"), epCover);
        tuneLib.markPlayed(g1Id, true); // Gamma is all-played, Beta has newest unheard (3000)

        const auto aEps = tuneLib.episodes(id1);
        const qint64 aNewest = aEps.at(0).id;
        const qint64 aOldest = aEps.at(1).id;
        tuneLib.markPlayed(aNewest, true); // Alpha still has 1 unheard at 1000

        const auto rows = tuneLib.shows();
        check(rows.size() == 3 && rows.at(0).id == id2 && rows.at(1).id == id1 && rows.at(2).id == id3,
              "sqlite-tuning: shows() orders unheard first then all-played");
        check(tuneLib.showUnheard(id1) == 1 && tuneLib.showUnheard(id2) == 1 && tuneLib.showUnheard(id3) == 0,
              "sqlite-tuning: showUnheard returns exact unplayed counts");
        check(tuneLib.showFeedUrl(id2) == QStringLiteral("https://example.test/b.xml"),
              "sqlite-tuning: showFeedUrl matches");

        // Queue JOIN + fallback cover + EXISTS dequeuePlayed()
        tuneLib.addToQueue(aOldest, false);
        tuneLib.addToQueue(g1Id, false);
        const auto qRows = tuneLib.queue();
        check(qRows.size() == 2
                  && qRows.at(0).showTitle == QStringLiteral("Alpha")
                  && qRows.at(0).imagePath == showCover
                  && qRows.at(1).showTitle == QStringLiteral("Gamma")
                  && qRows.at(1).imagePath == epCover,
              "sqlite-tuning: queue() JOIN returns show title and show-cover fallback");
        check(tuneLib.dequeuePlayed() == 1 && tuneLib.queueIds() == QList<qint64>{aOldest},
              "sqlite-tuning: dequeuePlayed() removes only played entries");

        // Single-transaction setUpdateCache round-trip
        tuneLib.setUpdateCache(QStringLiteral("current"), QStringLiteral("v0.4.10"), QStringLiteral("https://example.test/rel"), 123456);
        check(tuneLib.updateResult() == QStringLiteral("current")
                  && tuneLib.updateLatest() == QStringLiteral("v0.4.10")
                  && tuneLib.updateUrl() == QStringLiteral("https://example.test/rel")
                  && tuneLib.updateCheckedAt() == 123456,
              "sqlite-tuning: setUpdateCache persists all keys cleanly");

        // Verify persistent covering indexes and query plan via second read connection
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("sqlite-tuning-check"));
            db.setDatabaseName(tuneDbPath);
            check(db.open(), "sqlite-tuning: check db opens");
            QSqlQuery idxQ(db);
            QStringList idxNames;
            if (idxQ.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type='index'"))) {
                while (idxQ.next())
                    idxNames << idxQ.value(0).toString();
            }
            check(idxNames.contains(QStringLiteral("idx_episodes_show_published"))
                      && idxNames.contains(QStringLiteral("idx_episodes_show_played_published")),
                  "sqlite-tuning: both covering indexes exist in schema");

            QSqlQuery planQ(db);
            bool usedCovering = false;
            bool scannedEpisodesTable = false;
            if (planQ.exec(QStringLiteral(
                    "EXPLAIN QUERY PLAN"
                    " WITH s AS MATERIALIZED ("
                    "  SELECT id, feed_url, title, author, image_path,"
                    "   (SELECT COUNT(*) FROM episodes e WHERE e.show_id = shows.id AND e.played = 0) AS unheard,"
                    "   COALESCE((SELECT MAX(published_at) FROM episodes e WHERE e.show_id = shows.id), 0) AS newest,"
                    "   COALESCE((SELECT MAX(published_at) FROM episodes e WHERE e.show_id = shows.id AND e.played = 0), 0) AS youngest_unheard"
                    "  FROM shows)"
                    " SELECT id, feed_url, title, author, image_path, unheard, newest, youngest_unheard FROM s"
                    " ORDER BY CASE WHEN unheard > 0 THEN 0 ELSE 1 END,"
                    "  CASE WHEN unheard > 0 THEN youngest_unheard ELSE newest END DESC, title COLLATE NOCASE ASC"))) {
                while (planQ.next()) {
                    const QString detail = planQ.value(3).toString();
                    if (detail.contains(QStringLiteral("COVERING INDEX")))
                        usedCovering = true;
                    if (detail == QLatin1String("SCAN episodes") || detail == QLatin1String("SCAN e"))
                        scannedEpisodesTable = true;
                }
            }
            check(usedCovering && !scannedEpisodesTable, "sqlite-tuning: shows() plan uses covering indexes without scanning episodes");
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("sqlite-tuning-check"));

        // Backend: markPlayed does not double-reload shows; 304-only refresh skips reloadShows;
        // removeAllShows deletes shows and removes cached artwork files.
        QTcpServer notModServer;
        check(notModServer.listen(QHostAddress::LocalHost, 0), "sqlite-tuning: 304 server listens");
        QObject::connect(&notModServer, &QTcpServer::newConnection, &notModServer, [&notModServer]() {
            while (QTcpSocket *s = notModServer.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::readyRead, s, [s]() {
                    s->readAll();
                    s->write("HTTP/1.1 304 Not Modified\r\nConnection: close\r\n\r\n");
                    s->flush();
                    s->disconnectFromHost();
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        ParsedShow s304;
        s304.title = QStringLiteral("Cached304");
        const qint64 recentPub = QDateTime::currentSecsSinceEpoch() - 3600;
        s304.episodes = {makeEp("c1", "C1", recentPub)};
        FeedFetchMeta meta304;
        meta304.etag = QStringLiteral("\"v1\"");
        meta304.now = recentPub;
        meta304.full = true;
        const QString url304 = QStringLiteral("http://127.0.0.1:%1/feed.xml").arg(notModServer.serverPort());
        const qint64 id304 = tuneLib.upsertShow(url304, s304, &meta304);
        check(id304 > 0, "sqlite-tuning: 304 test show inserted");

        QSettings settings(Library::settingsPath(), QSettings::IniFormat);
        const qint64 savedRefreshStamp = settings.value(QStringLiteral("refresh/lastSuccessMs"), 0).toLongLong();
        settings.setValue(QStringLiteral("refresh/lastSuccessMs"), QDateTime::currentMSecsSinceEpoch());
        settings.sync();

        {
            Backend tuneBackend(tuneLib);
            QCoreApplication::processEvents();
            tuneBackend.openShow(id1);
            int libChangedCount = 0;
            QObject::connect(&tuneBackend, &Backend::libraryChanged, &tuneBackend, [&libChangedCount]() {
                ++libChangedCount;
            });
            tuneBackend.markPlayed(aOldest, true);
            check(libChangedCount == 1, "sqlite-tuning: markPlayed with open show reloads Shelf once");

            libChangedCount = 0;
            tuneBackend.openShow(id304);
            tuneBackend.refreshAll(false);
            // Only the 304 feed won't skip unless non-manual feeds hit network; other example.test feeds fail
            // DNS quickly, so test single-show refresh via openShow feed or check stop behavior directly.
            QElapsedTimer wt;
            wt.start();
            while (tuneBackend.busy() && wt.elapsed() < 5000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
            // No feed updated cleanly to Updated, and only non-304 feeds failed without modifying DB rows.
            check(!tuneBackend.busy() && libChangedCount == 0
                      && tuneBackend.status() == QStringLiteral("All podcasts updated."),
                  "sqlite-tuning: refresh with zero Updated feeds skips no-op Shelf reload");

            // totalUnheard and markLibraryPlayed(): updates Backend totalUnheard, cached models, and status.
            check(tuneBackend.totalUnheard() == 2, "mark-all-podcasts: initial totalUnheard across shows is 2");
            auto *s2Model = qobject_cast<EpisodeModel *>(tuneBackend.episodesFor(id2));
            int unheardChanged = 0;
            QObject::connect(&tuneBackend, &Backend::totalUnheardChanged, &tuneBackend, [&unheardChanged]() {
                ++unheardChanged;
            });
            tuneBackend.markLibraryPlayed();
            check(unheardChanged == 1 && tuneBackend.totalUnheard() == 0
                      && s2Model && s2Model->rowCount() == 1
                      && s2Model->data(s2Model->index(0), EpisodeModel::PlayedRole).toBool(),
                  "mark-all-podcasts: markLibraryPlayed clears totalUnheard and syncs cached models");

            // Instant pages: LibrarySearch::setScope populates scopeTitle without building index when empty,
            // and Backend::openShow reuses a warm model until library state changes.
            LibrarySearch instantSearch(tuneLib);
            instantSearch.setScope(id1);
            check(instantSearch.scopeTitle() == QStringLiteral("Alpha") && instantSearch.rowCount() == 0,
                  "instant-pages: LibrarySearch::setScope sets scopeTitle without indexing on empty query");
            instantSearch.setQuery(QStringLiteral("A1"));
            QElapsedTimer searchWt;
            searchWt.start();
            while (instantSearch.rowCount() == 0 && searchWt.elapsed() < 1000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            check(instantSearch.rowCount() == 1 && instantSearch.scopeTitle() == QStringLiteral("Alpha"),
                  "instant-pages: scoped LibrarySearch returns results once queried");

            tuneBackend.setEpisodeShowAll(true);
            tuneBackend.warmEpisodes(id2);
            auto *warmModel = qobject_cast<EpisodeModel *>(tuneBackend.episodesFor(id2));
            check(warmModel && warmModel->rowCount() == 1,
                  "instant-pages: warmEpisodes caches model for show 2");
            tuneBackend.openShow(id2);
            check(tuneBackend.openShowId() == id2 && tuneBackend.episodesFor(id2) == warmModel,
                  "instant-pages: openShow reuses cached EpisodeModel");
            tuneBackend.markPlayed(tuneLib.episodes(id2).first().id, false);
            tuneBackend.setEpisodeShowAll(false);
            tuneBackend.openShow(id2);
            check(warmModel->rowCount() == 1
                      && !warmModel->data(warmModel->index(0), EpisodeModel::PlayedRole).toBool(),
                  "instant-pages: openShow refreshes cached model after played/filter change");

            tuneBackend.removeAllShows();
            check(tuneBackend.showCount() == 0 && tuneBackend.queueCount() == 0
                      && !QFileInfo::exists(showCover) && !QFileInfo::exists(epCover),
                  "sqlite-tuning: removeAllShows clears DB, queue, and cached covers");
        }
        notModServer.close();
        settings.setValue(QStringLiteral("refresh/lastSuccessMs"), savedRefreshStamp);
        settings.sync();
    }

    {
        // Fewer idle wakeups: Theme and idle Backend start zero repeating QTimers,
        // and Backend tracks player state/position/exit via D-Bus signals & service watcher.
        QTemporaryDir idleDir;
        check(idleDir.isValid(), "idle-wakeups: temp dir");
        const QByteArray oldHypr = qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
        qunsetenv("HYPRLAND_INSTANCE_SIGNATURE");
        Theme idleTheme;
        if (!oldHypr.isNull())
            qputenv("HYPRLAND_INSTANCE_SIGNATURE", oldHypr);
        int activeThemeTimers = 0;
        for (QTimer *tm : idleTheme.findChildren<QTimer *>()) {
            if (tm->isActive() && !tm->isSingleShot())
                ++activeThemeTimers;
        }
        check(activeThemeTimers == 0, "idle-wakeups: Theme runs zero repeating timers without Hyprland");

        Library idleLib(idleDir.filePath(QStringLiteral("idle.db")));
        check(idleLib.isOpen(), "idle-wakeups: library opens");
        ParsedShow show;
        show.title = QStringLiteral("Idle Show");
        ParsedEpisode ep;
        ep.guid = QStringLiteral("idle-ep-1");
        ep.title = QStringLiteral("Idle Ep");
        ep.audioUrl = QStringLiteral("https://example.test/idle.mp3");
        ep.durationSecs = 120;
        show.episodes = {ep};
        const qint64 sId = idleLib.upsertShow(QStringLiteral("https://example.test/idle.xml"), show);
        const qint64 eId = idleLib.episodes(sId).first().id;

        QSettings settings(Library::settingsPath(), QSettings::IniFormat);
        const qint64 savedStamp = settings.value(QStringLiteral("refresh/lastSuccessMs"), 0).toLongLong();
        settings.setValue(QStringLiteral("refresh/lastSuccessMs"), QDateTime::currentMSecsSinceEpoch());
        settings.sync();
        {
            Backend idleBackend(idleLib);
            QCoreApplication::processEvents();
            auto countRepeatingTimers = [&idleBackend]() {
                int count = 0;
                for (QTimer *tm : idleBackend.findChildren<QTimer *>()) {
                    if (tm->isActive() && !tm->isSingleShot())
                        ++count;
                }
                return count;
            };
            check(countRepeatingTimers() == 0, "idle-wakeups: idle Backend runs zero repeating timers");

            auto bus = QDBusConnection::sessionBus();
            if (bus.isConnected()) {
                QVariantMap st;
                st.insert(QStringLiteral("episodeId"), eId);
                st.insert(QStringLiteral("showId"), sId);
                st.insert(QStringLiteral("title"), QStringLiteral("Idle Ep"));
                st.insert(QStringLiteral("showTitle"), QStringLiteral("Idle Show"));
                st.insert(QStringLiteral("status"), QStringLiteral("playing"));
                st.insert(QStringLiteral("position"), 12.5);
                st.insert(QStringLiteral("duration"), 120.0);
                QDBusMessage sigState = QDBusMessage::createSignal(
                    QStringLiteral("/com/github/allandehn/omaear"),
                    QStringLiteral("com.github.allandehn.omaear.Player"),
                    QStringLiteral("StateChanged"));
                sigState << st;

                QDBusMessage sigPos = QDBusMessage::createSignal(
                    QStringLiteral("/com/github/allandehn/omaear"),
                    QStringLiteral("com.github.allandehn.omaear.Player"),
                    QStringLiteral("PositionChanged"));
                sigPos << 24.75;

                // Signals sent while no connection owns kPlayerService must be ignored.
                bus.send(sigState);
                QElapsedTimer wt;
                wt.start();
                while (wt.elapsed() < 50) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    QThread::msleep(2);
                }
                check(idleBackend.playerEpisodeId() == 0,
                      "idle-wakeups: ignores signals from senders not owning kPlayerService");

                // Claim kPlayerService *after* Backend subscribed: signals from it now arrive.
                const QString svcName = QStringLiteral("com.github.allandehn.omaear.Player");
                if (bus.registerService(svcName)) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    // Legacy player (no positionSignals flag yet): enables fallback poll while playing.
                    bus.send(sigState);
                    wt.restart();
                    while (idleBackend.playerEpisodeId() != eId && wt.elapsed() < 1000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        QThread::msleep(2);
                    }
                    check(idleBackend.playerEpisodeId() == eId
                              && idleBackend.playerStatus() == QStringLiteral("playing")
                              && countRepeatingTimers() == 1,
                          "idle-wakeups: legacy player without positionSignals activates fallback poll during playback");

                    // Observing PositionChanged proves signal support and stops the fallback poll.
                    bus.send(sigPos);
                    wt.restart();
                    while (qAbs(idleBackend.playerPosition() - 24.75) > 0.1 && wt.elapsed() < 1000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        QThread::msleep(2);
                    }
                    check(qAbs(idleBackend.playerPosition() - 24.75) < 0.1
                              && countRepeatingTimers() == 0,
                          "idle-wakeups: Backend receives signals when player registers after window and drops fallback poll");

                    // Integer-second boundary updates with small sub-50ms deltas must still publish cleanly.
                    sigPos.setArguments({24.98});
                    bus.send(sigPos);
                    sigPos.setArguments({25.01});
                    bus.send(sigPos);
                    wt.restart();
                    while (idleBackend.playerPosition() < 25.0 && wt.elapsed() < 1000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        QThread::msleep(2);
                    }
                    check(qAbs(idleBackend.playerPosition() - 25.01) < 0.01,
                          "idle-wakeups: sub-50ms delta crossing integer second updates playerPosition");

                    // Seeking while paused updates/invalidates the cached fresh EpisodeModel for that show.
                    idleLib.setPosition(eId, 10000);
                    QVariantMap pausedState = st;
                    pausedState.insert(QStringLiteral("status"), QStringLiteral("paused"));
                    pausedState.insert(QStringLiteral("position"), 10.0);
                    pausedState.insert(QStringLiteral("positionSignals"), true);
                    sigState.setArguments({pausedState});
                    bus.send(sigState);
                    wt.restart();
                    while ((idleBackend.playerStatus() != QStringLiteral("paused")
                            || qAbs(idleBackend.playerPosition() - 10.0) > 0.1)
                           && wt.elapsed() < 1000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        QThread::msleep(2);
                    }
                    idleBackend.openShow(sId);
                    idleBackend.closeShow();
                    idleBackend.openShow(sId); // cached & marked fresh at 10000 ms
                    auto *pausedShowModel = qobject_cast<EpisodeModel *>(idleBackend.episodesFor(sId));
                    check(pausedShowModel && pausedShowModel->rowCount() == 1
                              && pausedShowModel->data(pausedShowModel->index(0), EpisodeModel::PositionRole).toInt() == 10000,
                          "instant-pages: warm paused show model starts with saved 10s position");
                    idleBackend.closeShow();

                    // Pause, seek to 45s, and return to the show.
                    idleLib.setPosition(eId, 45000);
                    pausedState.insert(QStringLiteral("position"), 45.0);
                    sigState.setArguments({pausedState});
                    bus.send(sigState);
                    wt.restart();
                    while (qAbs(idleBackend.playerPosition() - 45.0) > 0.1 && wt.elapsed() < 1000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        QThread::msleep(2);
                    }
                    idleBackend.openShow(sId);
                    pausedShowModel = qobject_cast<EpisodeModel *>(idleBackend.episodesFor(sId));
                    check(pausedShowModel && pausedShowModel->rowCount() == 1
                              && pausedShowModel->data(pausedShowModel->index(0), EpisodeModel::PositionRole).toInt() == 45000
                              && countRepeatingTimers() == 0,
                          "instant-pages: seeking while paused updates cached show row position and keeps 0 timers");
                    idleBackend.closeShow();

                    bus.unregisterService(svcName);
                    wt.restart();
                    while (idleBackend.playerEpisodeId() != 0 && wt.elapsed() < 1000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        QThread::msleep(2);
                    }
                    check(idleBackend.playerEpisodeId() == 0
                              && idleBackend.playerStatus() == QStringLiteral("stopped")
                              && countRepeatingTimers() == 0,
                          "idle-wakeups: serviceUnregistered resets stale player state");
                }
            }
        }
        settings.setValue(QStringLiteral("refresh/lastSuccessMs"), savedStamp);
        settings.sync();
    }

    // HTML entity decoding: named (Latin-1 / Nordic / punctuation), numeric, double-encoding, search, feed, DB migration.
    {
        const QString avistidIn = QStringLiteral(
            "Alle politisk interesserede har gennem hele ugen v&aelig;ret optaget af, hvorfor Mette Frederiksen"
            " i et interview valgte at bruge ordet &raquo;befolkningsudskiftning&laquo;. Ogs&aring; Hans Mortensen"
            " og Arne Hardis: &raquo;Jeg er n&aring;et frem til, at det var med en meget bevidst hensigt, at hun"
            " lagde dette depot frem til den videre ideologiske f&aelig;rd.&laquo;");
        const QString avistidExpected = QStringLiteral(
            "Alle politisk interesserede har gennem hele ugen været optaget af, hvorfor Mette Frederiksen"
            " i et interview valgte at bruge ordet \u00BBbefolkningsudskiftning\u00AB. Også Hans Mortensen"
            " og Arne Hardis: \u00BBJeg er nået frem til, at det var med en meget bevidst hensigt, at hun"
            " lagde dette depot frem til den videre ideologiske færd.\u00AB");
        check(decodeHtmlEntities(avistidIn) == avistidExpected,
              "entities: decodeHtmlEntities decodes Danish Avistid excerpt");

        const QString mixedIn = QStringLiteral(
            "&AElig;&oslash;&Oslash;&Aring;&ndash;&mdash;&hellip;&rsquo;a&nbsp;b"
            " &#230;&#xF8;&#146;&#x1F399; &amp;lt; &notanentity;");
        const QString mixedExpected = QStringLiteral(
            "ÆøØÅ\u2013\u2014\u2026\u2019a b"
            " æø\u2019\U0001F399 &lt; &notanentity;");
        check(decodeHtmlEntities(mixedIn) == mixedExpected,
              "entities: Latin-1, Nordic, punctuation, numeric/Win1252, double-encode & unknown");

        const QByteArray danishRss = R"(<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:content="http://purl.org/rss/1.0/modules/content/">
<channel>
  <title>Avistid &amp;ndash; Week&amp;nbsp;1</title>
  <description><![CDATA[<p>Nyheder &amp;analyse: &laquo;F&aelig;lles&raquo;</p>]]></description>
  <item>
    <title>Med ryggen mod brandmuren &amp;mdash; del&amp;nbsp;1</title>
    <guid>avistid-1</guid>
    <description><![CDATA[<p>V&aelig;ret &raquo;n&aring;et&laquo; til f&aelig;rd.</p>]]></description>
    <enclosure url="https://example.test/avistid-1.mp3" type="audio/mpeg"/>
  </item>
</channel>
</rss>)";
        QString feedErr;
        const auto danishShow = parseFeed(danishRss, QUrl(QStringLiteral("https://example.test/avistid.xml")), &feedErr);
        check(danishShow.has_value() && danishShow->episodes.size() == 1, "entities: parseFeed Danish feed parses");
        if (danishShow && danishShow->episodes.size() == 1) {
            check(danishShow->title == QStringLiteral("Avistid \u2013 Week 1"),
                  "entities: parseFeed decodes show title");
            check(danishShow->description == QStringLiteral("Nyheder &analyse: \u00ABFælles\u00BB"),
                  "entities: parseFeed decodes show description");
            check(danishShow->episodes.at(0).title == QStringLiteral("Med ryggen mod brandmuren \u2014 del 1"),
                  "entities: parseFeed decodes episode title");
            check(danishShow->episodes.at(0).description == QStringLiteral("Været \u00BBnået\u00AB til færd."),
                  "entities: parseFeed decodes CDATA HTML episode description");
        }

        check(LibrarySearch::plainFromHtml(QStringLiteral("<p>&aelig;&oslash;&aring; &raquo;test&laquo;</p>"))
                  == QStringLiteral("æøå \u00BBtest\u00AB"),
              "entities: LibrarySearch::plainFromHtml decodes Danish & guillemet entities");

        QTemporaryDir entDir;
        if (entDir.isValid()) {
            const QString dbPath = entDir.filePath(QStringLiteral("entities-migration.sqlite"));
            {
                Library seedLib(dbPath);
                check(seedLib.isOpen(), "entities: migration fixture db opens");
                ParsedShow show;
                show.title = QStringLiteral("Show&nbsp;&aelig;");
                show.author = QStringLiteral("S&oslash;ren &Aring;ge");
                ParsedEpisode ep;
                ep.guid = QStringLiteral("mig-1");
                ep.title = QStringLiteral("Ep &raquo;Test&laquo;");
                ep.description = QStringLiteral("V&aelig;ret n&aring;et til f&aelig;rd.");
                ep.audioUrl = QStringLiteral("https://example.test/mig-1.mp3");
                show.episodes.append(ep);
                const qint64 sid = seedLib.upsertShow(QStringLiteral("https://example.test/mig.xml"), show);
                check(sid > 0, "entities: migration fixture show inserted");
            }
            {
                auto rawDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("entities-mig-raw"));
                rawDb.setDatabaseName(dbPath);
                if (rawDb.open()) {
                    QSqlQuery rq(rawDb);
                    rq.exec(QStringLiteral("DELETE FROM settings WHERE key = 'migration.htmlEntitiesV1'"));
                    rawDb.close();
                }
            }
            QSqlDatabase::removeDatabase(QStringLiteral("entities-mig-raw"));

            {
                Library migratedLib(dbPath);
                check(migratedLib.isOpen(), "entities: migrated db reopens");
                const auto shows = migratedLib.shows();
                check(shows.size() == 1 && shows.at(0).title == QStringLiteral("Show æ")
                          && shows.at(0).author == QStringLiteral("Søren Åge"),
                      "entities: migration decodes existing show title and author");
                if (!shows.isEmpty()) {
                    const auto eps = migratedLib.episodes(shows.at(0).id);
                    check(eps.size() == 1
                              && eps.at(0).title == QStringLiteral("Ep \u00BBTest\u00AB")
                              && eps.at(0).description == QStringLiteral("Været nået til færd."),
                          "entities: migration decodes existing episode title and description");
                }
            }
            {
                auto chkDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("entities-mig-chk"));
                chkDb.setDatabaseName(dbPath);
                QString flag;
                if (chkDb.open()) {
                    QSqlQuery cq(chkDb);
                    if (cq.exec(QStringLiteral("SELECT value FROM settings WHERE key = 'migration.htmlEntitiesV1'"))
                        && cq.next()) {
                        flag = cq.value(0).toString();
                    }
                    chkDb.close();
                }
                check(flag == QStringLiteral("1"), "entities: migration records completion flag");
            }
            QSqlDatabase::removeDatabase(QStringLiteral("entities-mig-chk"));
        }
    }

    g_fails += runParallelRefreshSelfTest();

    if (g_fails == 0) {
        printf("ok\n");
        return 0;
    }
    fprintf(stderr, "%d failed\n", g_fails);
    return 1;
}
