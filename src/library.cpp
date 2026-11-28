#include <QSettings>
#include "library.h"
#include "feed.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <sys/stat.h>
#include <QVariant>

namespace {
int connectionSerial = 0;

QSqlDatabase dbOf(const QString &connection)
{
    return QSqlDatabase::database(connection);
}
}

QString Library::defaultPath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(base);
    return base + QStringLiteral("/library.db");
}

namespace {
// Move <parent>/<legacy> to newPath when newPath is absent (or an empty dir).
// rename(2) within one filesystem is atomic: the data is either all at the old
// path or all at the new one.
QString moveLegacyDir(const QString &newPath, const QString &legacy)
{
    QFileInfo target(newPath);
    const QString parent = target.absolutePath();
    if (legacy == newPath || !QFileInfo(legacy).isDir())
        return {};
    if (target.exists()) {
        QDir dir(newPath);
        if (!dir.isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
            return QStringLiteral("kept %1: %2 already has data").arg(legacy, newPath);
        if (!QDir().rmdir(newPath))
            return QStringLiteral("kept %1: cannot replace empty %2").arg(legacy, newPath);
    }
    QDir().mkpath(parent);
    if (!QDir().rename(legacy, newPath))
        return QStringLiteral("FAILED to move %1 -> %2").arg(legacy, newPath);
    return QStringLiteral("moved %1 -> %2").arg(legacy, newPath);
}
}

bool Library::migrateLegacyLocations(QString *message)
{
    QStringList log;
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    // Earlier builds kept data under an "allanjorch/" vendor folder, first as
    // "podcast", then as "omaear". Move whichever exists to the plain
    // ~/.local/share/omaear and ~/.cache/omaear (newest name first).
    const QString app = QCoreApplication::applicationName();
    const QStringList legacyNames = {QStringLiteral("allanjorch/") + app,
                                     QStringLiteral("allanjorch/") + QLatin1String(kLegacyAppName)};
    for (const QString &path : {data, cache}) {
        const QString parent = QFileInfo(path).absolutePath();
        for (const QString &name : legacyNames) {
            const QString line = moveLegacyDir(path, parent + QLatin1Char('/') + name);
            if (!line.isEmpty()) {
                log << line;
                break;
            }
        }
        QDir().rmdir(parent + QStringLiteral("/allanjorch")); // only if now empty
    }
    // QSettings file: was <config>/allanjorch/<app>.conf, now <config>/<app>.conf
    const QString configRoot = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString newConf = configRoot + QLatin1Char('/') + app + QStringLiteral(".conf");
    for (const QString &name : legacyNames) {
        const QString oldConf = configRoot + QLatin1Char('/') + name + QStringLiteral(".conf");
        if (QFileInfo::exists(oldConf) && !QFileInfo::exists(newConf)) {
            log << (QFile::rename(oldConf, newConf) ? QStringLiteral("moved %1 -> %2")
                                                    : QStringLiteral("FAILED to move %1 -> %2")).arg(oldConf, newConf);
            break;
        }
    }
    QDir().rmdir(configRoot + QStringLiteral("/allanjorch"));
    // Some builds wrote QSettings to "<config>/Unknown Organization/<app>.conf".
    // Merge it in; keys already in the current file win.
    const QString strayDir = configRoot + QStringLiteral("/Unknown Organization");
    const QString strayConf = strayDir + QLatin1Char('/') + app + QStringLiteral(".conf");
    if (QFileInfo::exists(strayConf)) {
        {
            QSettings from(strayConf, QSettings::IniFormat);
            QSettings to(newConf, QSettings::IniFormat);
            int merged = 0;
            for (const QString &key : from.allKeys()) {
                if (!to.contains(key)) {
                    to.setValue(key, from.value(key));
                    ++merged;
                }
            }
            to.sync();
            if (to.status() == QSettings::NoError) {
                QFile::remove(strayConf);
                log << QStringLiteral("merged %1 settings from %2 -> %3").arg(merged).arg(strayConf, newConf);
            }
        }
        QDir().rmdir(strayDir); // only if now empty
    }
    if (message)
        *message = log.join(QLatin1Char('\n'));
    return true;
}

QString Library::fileIdentity(const QString &path)
{
    struct stat st;
    if (::stat(QFile::encodeName(path).constData(), &st) != 0)
        return {};
    return QStringLiteral("%1:%2").arg(qulonglong(st.st_dev)).arg(qulonglong(st.st_ino));
}

QString Library::settingsPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QLatin1Char('/')
           + QCoreApplication::applicationName() + QStringLiteral(".conf");
}

Library::Library(const QString &path)
{
    m_connection = QStringLiteral("library-%1").arg(++connectionSerial);
    m_path = path.isEmpty() ? defaultPath() : path;
    QDir().mkpath(QFileInfo(m_path).absolutePath());

    auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(m_path);
    if (!db.open()) {
        m_error = db.lastError().text();
        return;
    }
    if (!migrate()) {
        db.close();
        return;
    }
    m_open = true;
    if (path.isEmpty()) {
        // Cover paths are absolute; after the cache dir moved from the legacy
        // name, point them at the new location (no-op once done).
        const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        const QString legacy = QFileInfo(cache).absolutePath() + QLatin1Char('/') + QLatin1String(kLegacyAppName);
        if (legacy != cache && setting(QStringLiteral("migration.legacyCoverPaths"), QString()) != cache) {
            const bool tx = db.transaction();
            bool ok = true;
            for (const char *table : {"shows", "episodes"}) {
                QSqlQuery q(db);
                q.prepare(QStringLiteral("UPDATE %1 SET image_path = ? || substr(image_path, ?)"
                                         " WHERE substr(image_path, 1, ?) = ?").arg(QLatin1String(table)));
                q.addBindValue(cache + QLatin1Char('/'));
                q.addBindValue(int(legacy.size()) + 2);
                q.addBindValue(int(legacy.size()) + 1);
                q.addBindValue(legacy + QLatin1Char('/'));
                if (!q.exec())
                    ok = false;
            }
            if (ok) {
                setSetting(QStringLiteral("migration.legacyCoverPaths"), cache);
                if (tx)
                    db.commit();
            } else if (tx) {
                db.rollback();
            }
        }
    }
}

Library::~Library()
{
    {
        auto db = dbOf(m_connection);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_connection);
}

bool Library::migrate()
{
    QSqlQuery q(dbOf(m_connection));
    const QStringList statements = {
        QStringLiteral("PRAGMA foreign_keys = ON"),
        QStringLiteral("PRAGMA journal_mode = WAL"),
        QStringLiteral("PRAGMA busy_timeout = 5000"),
        QStringLiteral("PRAGMA synchronous = NORMAL"),
        QStringLiteral("PRAGMA temp_store = MEMORY"),
        QStringLiteral("PRAGMA cache_size = -8000"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS shows ("
            " id INTEGER PRIMARY KEY,"
            " feed_url TEXT NOT NULL UNIQUE,"
            " title TEXT NOT NULL,"
            " author TEXT NOT NULL DEFAULT '',"
            " image_url TEXT NOT NULL DEFAULT '',"
            " image_path TEXT NOT NULL DEFAULT '')"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS episodes ("
            " id INTEGER PRIMARY KEY,"
            " show_id INTEGER NOT NULL REFERENCES shows(id) ON DELETE CASCADE,"
            " guid TEXT NOT NULL,"
            " title TEXT NOT NULL,"
            " description TEXT NOT NULL DEFAULT '',"
            " audio_url TEXT NOT NULL,"
            " image_url TEXT NOT NULL DEFAULT '',"
            " image_path TEXT NOT NULL DEFAULT '',"
            " published_at INTEGER NOT NULL DEFAULT 0,"
            " duration_secs INTEGER NOT NULL DEFAULT 0,"
            " played INTEGER NOT NULL DEFAULT 0,"
            " position_ms INTEGER NOT NULL DEFAULT 0,"
            " UNIQUE(show_id, guid))"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS settings ("
            " key TEXT PRIMARY KEY,"
            " value TEXT NOT NULL)"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS queue ("
            " episode_id INTEGER PRIMARY KEY REFERENCES episodes(id) ON DELETE CASCADE,"
            " position INTEGER NOT NULL)"),
    };
    for (const auto &sql : statements) {
        if (!q.exec(sql)) {
            m_error = q.lastError().text();
            return false;
        }
    }

    const QStringList episodeColumns = {
        QStringLiteral("description TEXT NOT NULL DEFAULT ''"),
        QStringLiteral("image_url TEXT NOT NULL DEFAULT ''"),
        QStringLiteral("image_path TEXT NOT NULL DEFAULT ''"),
    };
    // Refresh bookkeeping per feed (conditional GET validators, backoff clocks).
    const QStringList showColumns = {
        QStringLiteral("etag TEXT NOT NULL DEFAULT ''"),
        QStringLiteral("last_modified TEXT NOT NULL DEFAULT ''"),
        QStringLiteral("checked_at INTEGER NOT NULL DEFAULT 0"),
        QStringLiteral("full_at INTEGER NOT NULL DEFAULT 0"),
    };
    for (const auto &[table, columns] : {std::pair{QStringLiteral("episodes"), episodeColumns},
                                         std::pair{QStringLiteral("shows"), showColumns}}) {
        QStringList existing;
        if (!q.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
            m_error = q.lastError().text();
            return false;
        }
        while (q.next())
            existing.append(q.value(1).toString());
        for (const auto &column : columns) {
            const QString name = column.section(QLatin1Char(' '), 0, 0);
            if (existing.contains(name))
                continue;
            if (!q.exec(QStringLiteral("ALTER TABLE %1 ADD COLUMN %2").arg(table, column))) {
                m_error = q.lastError().text();
                return false;
            }
        }
    }

    const QStringList indexes = {
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_episodes_show_published"
            " ON episodes(show_id, published_at DESC, id DESC)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_episodes_show_played_published"
            " ON episodes(show_id, played, published_at DESC)"),
    };
    for (const auto &sql : indexes) {
        if (!q.exec(sql)) {
            m_error = q.lastError().text();
            return false;
        }
    }

    // One-time cleanup of HTML entities (e.g. &aelig;, &aring;, &raquo;) in stored rows.
    if (!q.exec(QStringLiteral("SELECT value FROM settings WHERE key = 'migration.htmlEntitiesV1'"))) {
        m_error = q.lastError().text();
        return false;
    }
    const bool entitiesDone = q.next() && q.value(0).toString() == QLatin1String("1");
    if (!entitiesDone) {
        auto db = dbOf(m_connection);
        if (!db.transaction()) {
            m_error = db.lastError().text();
            return false;
        }
        auto fail = [&]() {
            db.rollback();
            return false;
        };
        QSqlQuery epSel(db);
        if (!epSel.exec(QStringLiteral(
                "SELECT id, title, description FROM episodes"
                " WHERE title LIKE '%&%;%' OR description LIKE '%&%;%'"))) {
            m_error = epSel.lastError().text();
            return fail();
        }
        QSqlQuery epUpd(db);
        epUpd.prepare(QStringLiteral("UPDATE episodes SET title = ?, description = ? WHERE id = ?"));
        while (epSel.next()) {
            const qint64 id = epSel.value(0).toLongLong();
            const QString title = epSel.value(1).toString();
            const QString desc = epSel.value(2).toString();
            const QString cleanTitle = decodeHtmlEntities(title);
            const QString cleanDesc = decodeHtmlEntities(desc);
            if (cleanTitle != title || cleanDesc != desc) {
                epUpd.addBindValue(cleanTitle);
                epUpd.addBindValue(cleanDesc);
                epUpd.addBindValue(id);
                if (!epUpd.exec()) {
                    m_error = epUpd.lastError().text();
                    return fail();
                }
            }
        }
        QSqlQuery showSel(db);
        if (!showSel.exec(QStringLiteral(
                "SELECT id, title, author FROM shows"
                " WHERE title LIKE '%&%;%' OR author LIKE '%&%;%'"))) {
            m_error = showSel.lastError().text();
            return fail();
        }
        QSqlQuery showUpd(db);
        showUpd.prepare(QStringLiteral("UPDATE shows SET title = ?, author = ? WHERE id = ?"));
        while (showSel.next()) {
            const qint64 id = showSel.value(0).toLongLong();
            const QString title = showSel.value(1).toString();
            const QString author = showSel.value(2).toString();
            const QString cleanTitle = decodeHtmlEntities(title);
            const QString cleanAuthor = decodeHtmlEntities(author);
            if (cleanTitle != title || cleanAuthor != author) {
                showUpd.addBindValue(cleanTitle);
                showUpd.addBindValue(cleanAuthor);
                showUpd.addBindValue(id);
                if (!showUpd.exec()) {
                    m_error = showUpd.lastError().text();
                    return fail();
                }
            }
        }
        QSqlQuery mark(db);
        if (!mark.exec(QStringLiteral(
                "INSERT OR REPLACE INTO settings (key, value) VALUES ('migration.htmlEntitiesV1', '1')"))) {
            m_error = mark.lastError().text();
            return fail();
        }
        if (!db.commit()) {
            m_error = db.lastError().text();
            return false;
        }
    }
    return true;
}

QList<ShowRow> Library::shows() const
{
    QList<ShowRow> rows;
    QSqlQuery q(dbOf(m_connection));
    q.exec(QStringLiteral(
        "WITH s AS MATERIALIZED ("
        " SELECT id, feed_url, title, author, image_path,"
        "  (SELECT COUNT(*) FROM episodes e WHERE e.show_id = shows.id AND e.played = 0) AS unheard,"
        "  COALESCE((SELECT MAX(published_at) FROM episodes e WHERE e.show_id = shows.id), 0) AS newest,"
        "  COALESCE((SELECT MAX(published_at) FROM episodes e WHERE e.show_id = shows.id AND e.played = 0), 0) AS youngest_unheard"
        " FROM shows)"
        " SELECT id, feed_url, title, author, image_path, unheard, newest, youngest_unheard"
        " FROM s"
        " ORDER BY"
        "  CASE WHEN unheard > 0 THEN 0 ELSE 1 END,"
        "  CASE WHEN unheard > 0 THEN youngest_unheard ELSE newest END DESC,"
        "  title COLLATE NOCASE ASC"));
    while (q.next()) {
        ShowRow row;
        row.id = q.value(0).toLongLong();
        row.feedUrl = q.value(1).toString();
        row.title = q.value(2).toString();
        row.author = q.value(3).toString();
        row.imagePath = q.value(4).toString();
        row.unheard = q.value(5).toInt();
        row.newest = q.value(6).toLongLong();
        row.youngestUnheard = q.value(7).toLongLong();
        rows.append(row);
    }
    return rows;
}

QList<EpisodeRow> Library::episodes(qint64 showId) const
{
    QList<EpisodeRow> rows;
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "SELECT id, show_id, guid, title, description, audio_url, image_url, image_path,"
        " published_at, duration_secs, played, position_ms"
        " FROM episodes WHERE show_id = ?"
        " ORDER BY published_at DESC, id DESC"));
    q.addBindValue(showId);
    q.exec();
    while (q.next()) {
        EpisodeRow row;
        row.id = q.value(0).toLongLong();
        row.showId = q.value(1).toLongLong();
        row.guid = q.value(2).toString();
        row.title = q.value(3).toString();
        row.description = q.value(4).toString();
        row.audioUrl = q.value(5).toString();
        row.imageUrl = q.value(6).toString();
        row.imagePath = q.value(7).toString();
        row.published = q.value(8).toLongLong();
        row.durationSecs = q.value(9).toInt();
        row.played = q.value(10).toInt() != 0;
        row.positionMs = q.value(11).toInt();
        rows.append(row);
    }
    return rows;
}

EpisodeRow Library::episode(qint64 id) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "SELECT id, show_id, guid, title, description, audio_url, image_url, image_path,"
        " published_at, duration_secs, played, position_ms"
        " FROM episodes WHERE id = ?"));
    q.addBindValue(id);
    q.exec();
    EpisodeRow row;
    if (!q.next())
        return row;
    row.id = q.value(0).toLongLong();
    row.showId = q.value(1).toLongLong();
    row.guid = q.value(2).toString();
    row.title = q.value(3).toString();
    row.description = q.value(4).toString();
    row.audioUrl = q.value(5).toString();
    row.imageUrl = q.value(6).toString();
    row.imagePath = q.value(7).toString();
    row.published = q.value(8).toLongLong();
    row.durationSecs = q.value(9).toInt();
    row.played = q.value(10).toInt() != 0;
    row.positionMs = q.value(11).toInt();
    return row;
}

QString Library::showTitle(qint64 showId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT title FROM shows WHERE id = ?"));
    q.addBindValue(showId);
    q.exec();
    return q.next() ? q.value(0).toString() : QString();
}

QString Library::showFeedUrl(qint64 showId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT feed_url FROM shows WHERE id = ?"));
    q.addBindValue(showId);
    q.exec();
    return q.next() ? q.value(0).toString() : QString();
}

int Library::showUnheard(qint64 showId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM episodes WHERE show_id = ? AND played = 0"));
    q.addBindValue(showId);
    return (q.exec() && q.next()) ? q.value(0).toInt() : 0;
}

QString Library::showImage(qint64 showId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT image_path FROM shows WHERE id = ?"));
    q.addBindValue(showId);
    q.exec();
    return q.next() ? q.value(0).toString() : QString();
}

QString Library::showImageUrl(qint64 showId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT image_url FROM shows WHERE id = ?"));
    q.addBindValue(showId);
    q.exec();
    return q.next() ? q.value(0).toString() : QString();
}

qint64 Library::episodeByAudioUrl(const QString &audioUrl) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT id FROM episodes WHERE audio_url = ? ORDER BY id DESC LIMIT 1"));
    q.addBindValue(audioUrl);
    q.exec();
    return q.next() ? q.value(0).toLongLong() : 0;
}

FeedState Library::feedState(const QString &feedUrl) const
{
    FeedState st;
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "SELECT id, title, image_url, etag, last_modified, checked_at, full_at,"
        " COALESCE((SELECT MAX(published_at) FROM episodes e WHERE e.show_id = shows.id), 0)"
        " FROM shows WHERE feed_url = ?"));
    q.addBindValue(feedUrl);
    if (q.exec() && q.next()) {
        st.showId = q.value(0).toLongLong();
        st.title = q.value(1).toString();
        st.imageUrl = q.value(2).toString();
        st.etag = q.value(3).toString();
        st.lastModified = q.value(4).toString();
        st.checkedAt = q.value(5).toLongLong();
        st.fullAt = q.value(6).toLongLong();
        st.newest = q.value(7).toLongLong();
    }
    return st;
}

QSet<QString> Library::knownGuids(qint64 showId) const
{
    QSet<QString> guids;
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT guid FROM episodes WHERE show_id = ?"));
    q.addBindValue(showId);
    if (q.exec())
        while (q.next())
            guids.insert(q.value(0).toString());
    return guids;
}

void Library::noteFeedChecked(qint64 showId, qint64 now)
{
    QSqlQuery q(dbOf(m_connection));
    // Not rewritten when the stamp is under 10 minutes old: a repeated refresh then writes nothing,
    // and the backoff windows (6 h and more) don't care about ten minutes.
    q.prepare(QStringLiteral("UPDATE shows SET checked_at = ? WHERE id = ? AND checked_at < ?"));
    q.addBindValue(now);
    q.addBindValue(showId);
    q.addBindValue(now - 600);
    q.exec();
}

qint64 Library::upsertShow(const QString &feedUrl, const ParsedShow &parsed, const FeedFetchMeta *meta)
{
    auto db = dbOf(m_connection);
    if (!db.transaction())
        return 0;

    // A parse that stopped early may not have seen the channel's author: keep the stored one.
    const QString safeTitle = parsed.title.isNull() ? QStringLiteral("") : parsed.title;
    const QString safeImageUrl = parsed.imageUrl.isNull() ? QStringLiteral("") : parsed.imageUrl;
    QString author = parsed.author.isNull() ? QStringLiteral("") : parsed.author;
    QSqlQuery find(db);
    find.prepare(QStringLiteral("SELECT id, image_url, image_path, author FROM shows WHERE feed_url = ?"));
    find.addBindValue(feedUrl);
    if (!find.exec()) {
        db.rollback();
        return 0;
    }

    qint64 showId = 0;
    QString imageUrl;
    QString imagePath;
    if (find.next()) {
        showId = find.value(0).toLongLong();
        imageUrl = find.value(1).toString();
        imagePath = find.value(2).toString();
        if (meta && meta->partial && author.isEmpty()) {
            author = find.value(3).toString();
            if (author.isNull())
                author = QStringLiteral("");
        }
        QSqlQuery update(db);
        // Only touches the row when something differs (no write for an unchanged show).
        update.prepare(QStringLiteral(
            "UPDATE shows SET title = ?, author = ?, image_url = ? WHERE id = ?"
            " AND (title IS NOT ? OR author IS NOT ? OR image_url IS NOT ?)"));
        update.addBindValue(safeTitle);
        update.addBindValue(author);
        update.addBindValue(safeImageUrl);
        update.addBindValue(showId);
        update.addBindValue(safeTitle);
        update.addBindValue(author);
        update.addBindValue(safeImageUrl);
        if (!update.exec()) {
            db.rollback();
            return 0;
        }
        // A new image URL updates image_url above but keeps the on-disk cover
        // until a replacement file is installed. The caller still re-fetches
        // (FeedRefreshResult::coverUrlChanged) and swaps only when the bytes
        // actually change, so the shelf never blanks mid-refresh.
    } else {
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral(
            "INSERT INTO shows (feed_url, title, author, image_url) VALUES (?, ?, ?, ?)"));
        insert.addBindValue(feedUrl);
        insert.addBindValue(safeTitle);
        insert.addBindValue(author);
        insert.addBindValue(safeImageUrl);
        if (!insert.exec()) {
            db.rollback();
            return 0;
        }
        showId = insert.lastInsertId().toLongLong();
    }

    struct PreviousEpisodeImage {
        QString imageUrl;
        QString imagePath;
        QString title;
        QString description;
        QString audioUrl;
        qint64 published = 0;
        int durationSecs = 0;
    };
    // Looked up per parsed episode, so a refresh that parsed 20 items reads 20 rows, not the show's whole history.
    QSqlQuery lookup(db);
    if (!lookup.prepare(QStringLiteral(
            "SELECT image_url, image_path, title, description, audio_url, published_at, duration_secs"
            " FROM episodes WHERE show_id = ? AND guid = ?"))) {
        m_error = lookup.lastError().text();
        db.rollback();
        return 0;
    }

    QSqlQuery upsert(db);
    if (!upsert.prepare(QStringLiteral(
        "INSERT INTO episodes (show_id, guid, title, description, audio_url, image_url,"
        " published_at, duration_secs)"
        " VALUES (?, ?, ?, COALESCE(?, ''), ?, COALESCE(?, ''), ?, ?)"
        " ON CONFLICT(show_id, guid) DO UPDATE SET"
        "  title = excluded.title,"
        "  description = COALESCE(excluded.description, ''),"
        "  audio_url = excluded.audio_url,"
        "  image_url = COALESCE(excluded.image_url, ''),"
        "  image_path = CASE WHEN COALESCE(excluded.image_url, '') = episodes.image_url"
        "                    THEN episodes.image_path ELSE '' END,"
        "  published_at = excluded.published_at,"
        "  duration_secs = CASE WHEN excluded.duration_secs > 0 THEN excluded.duration_secs"
        "                       ELSE episodes.duration_secs END"))) {
        m_error = upsert.lastError().text();
        db.rollback();
        return 0;
    }
    for (const auto &ep : parsed.episodes) {
        lookup.addBindValue(showId);
        lookup.addBindValue(ep.guid);
        PreviousEpisodeImage previous;
        bool known = false;
        if (lookup.exec() && lookup.next()) {
            known = true;
            previous = PreviousEpisodeImage{lookup.value(0).toString(), lookup.value(1).toString(),
                                            lookup.value(2).toString(), lookup.value(3).toString(),
                                            lookup.value(4).toString(), lookup.value(5).toLongLong(),
                                            lookup.value(6).toInt()};
        }
        lookup.finish();
        // Same as the stored row: nothing to write (the conflict update would be a no-op).
        if (known && previous.title == ep.title && previous.description == ep.description
            && previous.audioUrl == ep.audioUrl && previous.imageUrl == ep.imageUrl
            && previous.published == ep.published
            && (ep.durationSecs <= 0 || previous.durationSecs == ep.durationSecs))
            continue;
        if (known && previous.imageUrl != ep.imageUrl && !previous.imagePath.isEmpty())
            QFile::remove(previous.imagePath);
        upsert.addBindValue(showId);
        upsert.addBindValue(ep.guid);
        upsert.addBindValue(ep.title);
        upsert.addBindValue(ep.description);
        upsert.addBindValue(ep.audioUrl);
        upsert.addBindValue(ep.imageUrl);
        upsert.addBindValue(ep.published);
        upsert.addBindValue(ep.durationSecs);
        if (!upsert.exec()) {
            m_error = upsert.lastError().text();
            db.rollback();
            return 0;
        }
        upsert.finish();
    }

    if (!imagePath.isEmpty() && imageUrl == parsed.imageUrl) {
        QSqlQuery keep(db);
        keep.prepare(QStringLiteral("UPDATE shows SET image_path = ? WHERE id = ?"));
        keep.addBindValue(imagePath);
        keep.addBindValue(showId);
        keep.exec();
    }

    if (meta) {
        QSqlQuery note(db);
        note.prepare(QStringLiteral(
            "UPDATE shows SET etag = ?, last_modified = ?, checked_at = ?,"
            " full_at = CASE WHEN ? THEN ? ELSE full_at END WHERE id = ?"));
        // Empty, never NULL: the columns are NOT NULL.
        note.addBindValue(meta->etag.isNull() ? QStringLiteral("") : meta->etag);
        note.addBindValue(meta->lastModified.isNull() ? QStringLiteral("") : meta->lastModified);
        note.addBindValue(meta->now);
        note.addBindValue(meta->full ? 1 : 0);
        note.addBindValue(meta->now);
        note.addBindValue(showId);
        if (!note.exec()) {
            m_error = note.lastError().text();
            db.rollback();
            return 0;
        }
    }

    if (testInsideUpsert)
        testInsideUpsert(showId);
    if (!db.commit())
        return 0;
    return showId;
}

void Library::setShowImage(qint64 showId, const QString &imageUrl, const QString &imagePath)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE shows SET image_url = ?, image_path = ? WHERE id = ?"));
    q.addBindValue(imageUrl);
    q.addBindValue(imagePath);
    q.addBindValue(showId);
    q.exec();
}

void Library::setEpisodeImage(qint64 episodeId, const QString &imageUrl, const QString &imagePath)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE episodes SET image_url = ?, image_path = ? WHERE id = ?"));
    q.addBindValue(imageUrl);
    q.addBindValue(imagePath);
    q.addBindValue(episodeId);
    q.exec();
}

void Library::clearShowImagePath(qint64 showId)
{
    const QString path = showImage(showId);
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE shows SET image_path = '' WHERE id = ?"));
    q.addBindValue(showId);
    q.exec();
    if (!path.isEmpty())
        QFile::remove(path);
}

void Library::clearEpisodeImagePath(qint64 episodeId)
{
    const QString path = episode(episodeId).imagePath;
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE episodes SET image_path = '' WHERE id = ?"));
    q.addBindValue(episodeId);
    q.exec();
    if (!path.isEmpty())
        QFile::remove(path);
}

bool Library::removeShow(qint64 showId)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("DELETE FROM shows WHERE id = ?"));
    q.addBindValue(showId);
    return q.exec();
}

bool Library::removeAllShows()
{
    auto db = dbOf(m_connection);
    const bool tx = db.transaction();
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("DELETE FROM shows"))) {
        if (tx)
            db.rollback();
        return false;
    }
    return tx ? db.commit() : true;
}

QStringList Library::allCachedImagePaths() const
{
    QStringList paths;
    QSqlQuery q(dbOf(m_connection));
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral(
            "SELECT image_path FROM shows WHERE image_path != ''"
            " UNION ALL"
            " SELECT image_path FROM episodes WHERE image_path != ''")))
        return paths;
    while (q.next())
        paths.append(q.value(0).toString());
    return paths;
}

int Library::markPlayed(qint64 episodeId, bool played)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE episodes SET played = ? WHERE id = ? AND played != ?"));
    q.addBindValue(played ? 1 : 0);
    q.addBindValue(episodeId);
    q.addBindValue(played ? 1 : 0);
    if (!q.exec())
        return 0;
    return q.numRowsAffected();
}

int Library::markAllPlayed(qint64 showId)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE episodes SET played = 1 WHERE show_id = ? AND played = 0"));
    q.addBindValue(showId);
    if (!q.exec())
        return 0;
    return q.numRowsAffected();
}

int Library::markLibraryPlayed()
{
    QSqlQuery q(dbOf(m_connection));
    if (!q.exec(QStringLiteral("UPDATE episodes SET played = 1 WHERE played = 0")))
        return 0;
    return q.numRowsAffected();
}

int Library::markOlderPlayed(qint64 episodeId)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "UPDATE episodes SET played = 1 WHERE played = 0"
        " AND show_id = (SELECT show_id FROM episodes WHERE id = ?)"
        " AND published_at < (SELECT published_at FROM episodes WHERE id = ?)"));
    q.addBindValue(episodeId);
    q.addBindValue(episodeId);
    if (!q.exec())
        return 0;
    return q.numRowsAffected();
}

int Library::markNewerPlayed(qint64 episodeId)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "UPDATE episodes SET played = 1 WHERE played = 0"
        " AND show_id = (SELECT show_id FROM episodes WHERE id = ?)"
        " AND published_at > (SELECT published_at FROM episodes WHERE id = ?)"));
    q.addBindValue(episodeId);
    q.addBindValue(episodeId);
    if (!q.exec())
        return 0;
    return q.numRowsAffected();
}

void Library::setPosition(qint64 episodeId, int positionMs)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("UPDATE episodes SET position_ms = ? WHERE id = ?"));
    q.addBindValue(qMax(0, positionMs));
    q.addBindValue(episodeId);
    q.exec();
}

qint64 Library::adjacent(qint64 episodeId, bool older, bool unplayedOnly) const
{
    const EpisodeRow current = episode(episodeId);
    if (current.id == 0)
        return 0;

    QString sql = QStringLiteral(
        "SELECT id FROM episodes WHERE show_id = ? AND (");
    if (older) {
        sql += QStringLiteral(
            "published_at < ? OR (published_at = ? AND id < ?))");
    } else {
        sql += QStringLiteral(
            "published_at > ? OR (published_at = ? AND id > ?))");
    }
    if (unplayedOnly)
        sql += QStringLiteral(" AND played = 0");
    sql += older ? QStringLiteral(" ORDER BY published_at DESC, id DESC LIMIT 1")
                 : QStringLiteral(" ORDER BY published_at ASC, id ASC LIMIT 1");

    QSqlQuery q(dbOf(m_connection));
    q.prepare(sql);
    q.addBindValue(current.showId);
    q.addBindValue(current.published);
    q.addBindValue(current.published);
    q.addBindValue(current.id);
    q.exec();
    return q.next() ? q.value(0).toLongLong() : 0;
}

QList<qint64> Library::episodeIdsViaHost(const QString &host) const
{
    QList<qint64> ids;
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "SELECT e.id FROM episodes e JOIN shows s ON s.id = e.show_id"
        " WHERE s.feed_url LIKE ? OR e.audio_url LIKE ?"));
    const QString like = QLatin1Char('%') + host + QLatin1Char('%');
    q.addBindValue(like);
    q.addBindValue(like);
    if (q.exec())
        while (q.next())
            ids.append(q.value(0).toLongLong());
    return ids;
}

QString Library::audioCacheUa() const
{
    return setting(QStringLiteral("audio_cache_ua"), QString());
}

void Library::setAudioCacheUa(const QString &generation)
{
    setSetting(QStringLiteral("audio_cache_ua"), generation);
}

QString Library::setting(const QString &key, const QString &fallback) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT value FROM settings WHERE key = ?"));
    q.addBindValue(key);
    q.exec();
    return q.next() ? q.value(0).toString() : fallback;
}

void Library::setSetting(const QString &key, const QString &value)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral(
        "INSERT INTO settings (key, value) VALUES (?, ?)"
        " ON CONFLICT(key) DO UPDATE SET value = excluded.value"));
    q.addBindValue(key);
    q.addBindValue(value.isNull() ? QStringLiteral("") : value);
    q.exec();
}

const QList<double> &Library::ratePresets()
{
    static const QList<double> presets = {0.75, 1.0, 1.25, 1.5, 1.75, 2.0};
    return presets;
}

double Library::snapRate(double rate)
{
    double best = 1.0;
    for (double p : ratePresets()) {
        if (qAbs(p - rate) < qAbs(best - rate) - 1e-9)
            best = p;
    }
    return best;
}

double Library::storedRate() const
{
    bool ok = false;
    const double value = setting(QStringLiteral("rate"), QStringLiteral("1")).toDouble(&ok);
    return ok ? value : 1.0;
}

double Library::rate() const
{
    const double value = storedRate();
    if (value <= 0 || value > 3.0)
        return 1.0;
    return snapRate(value);
}

void Library::setRate(double rate)
{
    setSetting(QStringLiteral("rate"), QString::number(rate, 'f', 2));
}

double Library::volume() const
{
    bool ok = false;
    const double value = setting(QStringLiteral("volume"), QStringLiteral("1")).toDouble(&ok);
    if (!ok || value < 0.0 || value > 1.0)
        return 1.0;
    return value;
}

void Library::setVolume(double volume)
{
    const double clamped = qBound(0.0, volume, 1.0);
    setSetting(QStringLiteral("volume"), QString::number(clamped, 'f', 3));
}

bool Library::queueAutoplay() const
{
    return setting(QStringLiteral("queue.autoplay"), QStringLiteral("1")) == QStringLiteral("1");
}

void Library::setQueueAutoplay(bool on)
{
    setSetting(QStringLiteral("queue.autoplay"), on ? QStringLiteral("1") : QStringLiteral("0"));
}

bool Library::motionTryout() const
{
    // Off until the user turns "Navigation animation" on (Shelf and show ⋯ menus).
    return setting(QStringLiteral("ui.motionTryout"), QStringLiteral("0")) == QStringLiteral("1");
}

void Library::setMotionTryout(bool on)
{
    setSetting(QStringLiteral("ui.motionTryout"), on ? QStringLiteral("1") : QStringLiteral("0"));
}

bool Library::mono() const
{
    return setting(QStringLiteral("playback.mono"), QStringLiteral("0")) == QStringLiteral("1");
}

void Library::setMono(bool on)
{
    setSetting(QStringLiteral("playback.mono"), on ? QStringLiteral("1") : QStringLiteral("0"));
}

double Library::volumeBeforeMute() const
{
    bool ok = false;
    const double value = setting(QStringLiteral("volume_before_mute"), QStringLiteral("0")).toDouble(&ok);
    return ok ? qBound(0.0, value, 1.0) : 0.0;
}

void Library::setVolumeBeforeMute(double volume)
{
    setSetting(QStringLiteral("volume_before_mute"), QString::number(qBound(0.0, volume, 1.0), 'f', 3));
}

qint64 Library::lastPlayedEpisodeId() const
{
    bool ok = false;
    const qint64 value = setting(QStringLiteral("player.lastEpisode"), QStringLiteral("0")).toLongLong(&ok);
    if (!ok || value < 0)
        return 0;
    return value;
}

void Library::setLastPlayedEpisodeId(qint64 episodeId)
{
    setSetting(QStringLiteral("player.lastEpisode"),
               QString::number(qMax<qint64>(0, episodeId)));
}

QString Library::shelfView() const
{
    return setting(QStringLiteral("shelf.view"), QStringLiteral("gallery")) == QStringLiteral("list")
        ? QStringLiteral("list")
        : QStringLiteral("gallery");
}

void Library::setShelfView(const QString &view)
{
    setSetting(QStringLiteral("shelf.view"),
               view == QStringLiteral("list") ? QStringLiteral("list") : QStringLiteral("gallery"));
}

int Library::shelfColumns() const
{
    bool ok = false;
    const int value = setting(QStringLiteral("shelf.columns"), QStringLiteral("6")).toInt(&ok);
    if (!ok)
        return 6;
    return qBound(1, value, 10);
}

void Library::setShelfColumns(int columns)
{
    setSetting(QStringLiteral("shelf.columns"), QString::number(qBound(1, columns, 10)));
}

int Library::listCoverSize() const
{
    // One shared list-cover size for Shelf list, Episodes and Queue: five steps,
    // 0 (44px) through 4 (160px); a new library starts at 2 (88px). Older
    // libraries carried separate keys: the Episodes value (the template) wins,
    // then the Shelf one, else 2.
    for (const QString &key : {QStringLiteral("list.coverSize"), QStringLiteral("show.listSize"),
                               QStringLiteral("shelf.listSize")}) {
        bool ok = false;
        const int value = setting(key, QString()).toInt(&ok);
        if (ok)
            return qBound(0, value, 4);
    }
    return 2;
}

void Library::setListCoverSize(int size)
{
    setSetting(QStringLiteral("list.coverSize"), QString::number(qBound(0, size, 4)));
}

bool Library::shelfShowAll() const
{
    return setting(QStringLiteral("shelf.showAll"), QStringLiteral("1")) != QStringLiteral("0");
}

void Library::setShelfShowAll(bool showAll)
{
    setSetting(QStringLiteral("shelf.showAll"), showAll ? QStringLiteral("1") : QStringLiteral("0"));
}

bool Library::episodeShowAll() const
{
    return setting(QStringLiteral("show.showAll"), QStringLiteral("1")) != QStringLiteral("0");
}

void Library::setEpisodeShowAll(bool showAll)
{
    setSetting(QStringLiteral("show.showAll"), showAll ? QStringLiteral("1") : QStringLiteral("0"));
}

QStringList Library::feedUrls() const
{
    QStringList urls;
    QSqlQuery q(dbOf(m_connection));
    q.exec(QStringLiteral("SELECT feed_url FROM shows ORDER BY title COLLATE NOCASE"));
    while (q.next())
        urls.append(q.value(0).toString());
    return urls;
}

QList<qint64> Library::queueIds() const
{
    QList<qint64> ids;
    QSqlQuery q(dbOf(m_connection));
    q.exec(QStringLiteral(
        "SELECT q.episode_id FROM queue q JOIN episodes e ON e.id = q.episode_id"
        " ORDER BY q.position"));
    while (q.next())
        ids.append(q.value(0).toLongLong());
    return ids;
}

QList<EpisodeRow> Library::queue() const
{
    QList<EpisodeRow> rows;
    QSqlQuery q(dbOf(m_connection));
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral(
            "SELECT e.id, e.show_id, e.guid, e.title, e.description, e.audio_url,"
            " e.image_url, e.image_path, e.published_at, e.duration_secs,"
            " e.played, e.position_ms, s.title, s.image_path"
            " FROM queue q"
            " JOIN episodes e ON e.id = q.episode_id"
            " JOIN shows s ON s.id = e.show_id"
            " ORDER BY q.position")))
        return rows;
    while (q.next()) {
        EpisodeRow row;
        row.id = q.value(0).toLongLong();
        row.showId = q.value(1).toLongLong();
        row.guid = q.value(2).toString();
        row.title = q.value(3).toString();
        row.description = q.value(4).toString();
        row.audioUrl = q.value(5).toString();
        row.imageUrl = q.value(6).toString();
        row.imagePath = q.value(7).toString();
        row.published = q.value(8).toLongLong();
        row.durationSecs = q.value(9).toInt();
        row.played = q.value(10).toInt() != 0;
        row.positionMs = q.value(11).toInt();
        row.showTitle = q.value(12).toString();
        if (row.imagePath.isEmpty() || !QFileInfo::exists(row.imagePath))
            row.imagePath = q.value(13).toString();
        rows.append(row);
    }
    return rows;
}

bool Library::isQueued(qint64 episodeId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT 1 FROM queue WHERE episode_id = ?"));
    q.addBindValue(episodeId);
    return q.exec() && q.next();
}

qint64 Library::queueHead() const
{
    const QList<qint64> ids = queueIds();
    return ids.isEmpty() ? 0 : ids.first();
}

qint64 Library::queueAfter(qint64 current) const
{
    const QList<qint64> ids = queueIds();
    const int at = ids.indexOf(current);
    if (at < 0)
        return ids.isEmpty() ? 0 : ids.first();
    return at + 1 < ids.size() ? ids.at(at + 1) : 0;
}

qint64 Library::finishQueued(qint64 finished)
{
    const qint64 next = queueAfter(finished);
    removeFromQueue(finished);
    return next;
}

void Library::addToQueue(qint64 episodeId, bool atTop)
{
    if (episodeId == 0 || episode(episodeId).id == 0)
        return;
    QList<qint64> ids = queueIds();
    ids.removeAll(episodeId);
    if (atTop)
        ids.prepend(episodeId);
    else
        ids.append(episodeId);
    setQueueOrder(ids);
}

int Library::dequeuePlayed()
{
    QSqlQuery q(dbOf(m_connection));
    if (!q.exec(QStringLiteral(
            "DELETE FROM queue WHERE EXISTS (SELECT 1 FROM episodes e WHERE e.id = queue.episode_id AND e.played = 1)")))
        return 0;
    return q.numRowsAffected();
}

bool Library::removeFromQueue(qint64 episodeId)
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("DELETE FROM queue WHERE episode_id = ?"));
    q.addBindValue(episodeId);
    return q.exec() && q.numRowsAffected() > 0;
}

void Library::setQueueOrder(const QList<qint64> &ids)
{
    auto db = dbOf(m_connection);
    db.transaction();
    QSqlQuery q(db);
    q.exec(QStringLiteral("DELETE FROM queue"));
    q.prepare(QStringLiteral("INSERT OR IGNORE INTO queue (episode_id, position) VALUES (?, ?)"));
    int pos = 0;
    for (qint64 id : ids) {
        q.addBindValue(id);
        q.addBindValue(pos++);
        q.exec();
    }
    db.commit();
}

void Library::clearQueue()
{
    QSqlQuery q(dbOf(m_connection));
    q.exec(QStringLiteral("DELETE FROM queue"));
}

bool Library::hasShow(qint64 showId) const
{
    QSqlQuery q(dbOf(m_connection));
    q.prepare(QStringLiteral("SELECT 1 FROM shows WHERE id = ?"));
    q.addBindValue(showId);
    return q.exec() && q.next();
}

double Library::nowPlayingArtScale() const
{
    // Fraction of the Now Playing text column width the cover fills (0.2 .. 1.0).
    bool ok = false;
    const double value = setting(QStringLiteral("nowPlaying.artScale"), QStringLiteral("1")).toDouble(&ok);
    if (!ok)
        return 1.0;
    return qBound(0.2, value, 1.0);
}

void Library::setNowPlayingArtScale(double scale)
{
    setSetting(QStringLiteral("nowPlaying.artScale"), QString::number(qBound(0.2, scale, 1.0), 'f', 2));
}

QString Library::exploreCountry() const
{
    const QString code = setting(QStringLiteral("explore.country"), QString()).trimmed().toLower();
    return code.size() == 2 ? code : QString();
}

void Library::setExploreCountry(const QString &code)
{
    const QString clean = code.trimmed().toLower();
    // Non-null empty string: a null QString binds as SQL NULL and the write fails.
    setSetting(QStringLiteral("explore.country"), clean.size() == 2 ? clean : QStringLiteral(""));
}

bool Library::updateCheckEnabled() const
{
    // Missing key stays on. Only an explicit 0 turns the check off.
    return setting(QStringLiteral("updates.check"), QStringLiteral("1")) != QStringLiteral("0");
}

qint64 Library::updateCheckedAt() const
{
    bool ok = false;
    const qint64 value = setting(QStringLiteral("updates.checkedAt"), QStringLiteral("0")).toLongLong(&ok);
    return ok ? value : 0;
}

QString Library::updateResult() const
{
    return setting(QStringLiteral("updates.result"), QString());
}

QString Library::updateLatest() const
{
    return setting(QStringLiteral("updates.latest"), QString());
}

QString Library::updateUrl() const
{
    return setting(QStringLiteral("updates.url"), QString());
}

void Library::setUpdateCache(const QString &result, const QString &latest, const QString &url, qint64 checkedAtMs)
{
    auto db = dbOf(m_connection);
    const bool tx = db.transaction();
    setSetting(QStringLiteral("updates.result"), result);
    // A null QString binds as SQL NULL and the write fails.
    setSetting(QStringLiteral("updates.latest"), latest.isNull() ? QStringLiteral("") : latest);
    setSetting(QStringLiteral("updates.url"), url.isNull() ? QStringLiteral("") : url);
    setSetting(QStringLiteral("updates.checkedAt"), QString::number(checkedAtMs));
    if (tx)
        db.commit();
}

QList<SearchRow> Library::searchRows() const
{
    QList<SearchRow> rows;
    QSqlQuery q(dbOf(m_connection));
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral(
            "SELECT e.id, e.show_id, e.title, e.description, e.image_path, e.published_at, "
            "e.duration_secs, e.played, e.position_ms, s.image_path "
            "FROM episodes e JOIN shows s ON s.id = e.show_id")))
        return rows;
    QHash<QString, bool> exists;
    auto fileOk = [&exists](const QString &path) {
        if (path.isEmpty())
            return false;
        auto it = exists.constFind(path);
        if (it != exists.constEnd())
            return it.value();
        const bool ok = QFileInfo::exists(path);
        exists.insert(path, ok);
        return ok;
    };
    while (q.next()) {
        SearchRow row;
        row.id = q.value(0).toLongLong();
        row.showId = q.value(1).toLongLong();
        row.title = q.value(2).toString();
        row.description = q.value(3).toString();
        row.imagePath = q.value(4).toString();
        row.published = q.value(5).toLongLong();
        row.durationSecs = q.value(6).toInt();
        row.played = q.value(7).toInt() != 0;
        row.positionMs = q.value(8).toInt();
        if (!fileOk(row.imagePath))
            row.imagePath = q.value(9).toString();
        rows.append(row);
    }
    return rows;
}

QString Library::searchSignature() const
{
    QSqlQuery q(dbOf(m_connection));
    if (!q.exec(QStringLiteral(
            "SELECT count(*), max(id), total(length(title)), total(length(description)), "
            "(SELECT group_concat(id || ':' || title || ':' || image_path) FROM shows) FROM episodes"))
        || !q.next())
        return QString();
    return QStringList{q.value(0).toString(), q.value(1).toString(), q.value(2).toString(),
                       q.value(3).toString(), q.value(4).toString()}.join(QLatin1Char('|'));
}

QHash<qint64, QPair<bool, int>> Library::playState() const
{
    QHash<qint64, QPair<bool, int>> state;
    QSqlQuery q(dbOf(m_connection));
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral("SELECT id, played, position_ms FROM episodes")))
        return state;
    while (q.next())
        state.insert(q.value(0).toLongLong(), qMakePair(q.value(1).toInt() != 0, q.value(2).toInt()));
    return state;
}
