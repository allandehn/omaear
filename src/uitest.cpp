// Headless UI self-test (OMAEAR_UI_TEST=1, offscreen, temp library only).
// Drives the real window with synthetic mouse events delivered to THIS
// process's QQuickWindow, then quits with 0 (pass) or 1 (fail).
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QLinearGradient>
#include <QPainter>
#include <QStandardPaths>
#include <QUrl>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QCursor>
#include <QGuiApplication>
#include <QCoreApplication>
#include <QImage>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QThread>
#include <QTimer>
#include <QEventLoop>
#include <algorithm>
#include <functional>
#include <memory>

#include "explore.h"
#include "covercache.h"
#include <fstream>
#include <sstream>
#include <sys/resource.h>

namespace {
// Offline Explore results for the UI tests (the test container has no network):
// n coloured covers written under the throwaway cache dir, handed to the model.
void seedExplore(QQmlApplicationEngine &engine, int n)
{
    auto *ex = qobject_cast<Explore *>(engine.rootContext()->contextProperty(QStringLiteral("explore")).value<QObject *>());
    if (!ex)
        return;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/explore-seed");
    QDir().mkpath(dir);
    QList<ExploreResult> rows;
    for (int i = 0; i < n; ++i) {
        QImage img(400, 400, QImage::Format_RGB32);
        QPainter p(&img);
        QLinearGradient g(0, 0, 400, 400);
        g.setColorAt(0, QColor::fromHsv((i * 47) % 360, 140, 220));
        g.setColorAt(1, QColor::fromHsv((i * 47 + 40) % 360, 200, 120));
        p.fillRect(img.rect(), g);
        p.end();
        const QString path = dir + QStringLiteral("/seed-%1.png").arg(i);
        img.save(path);
        ExploreResult r;
        r.id = 1000 + i;
        r.title = QStringLiteral("Seeded podcast %1").arg(i + 1);
        r.author = QStringLiteral("Test publisher");
        r.cover = QUrl::fromLocalFile(path).toString();
        r.genre = QStringLiteral("Technology");
        r.trackCount = 12 + i;
        r.released = 1793921400;
        r.feedUrl = QStringLiteral("file:///nonexistent-%1.xml").arg(i);
        rows << r;
    }
    ex->results()->setRows(rows);
}

// Throwaway-HOME theme files, for the live-theme checks (HOME is the test's own tree).
QString themeDir() { return QDir::homePath() + QStringLiteral("/.local/state/omarchy/current/theme"); }
void writeFile(const QString &path, const QString &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(text.toUtf8());
}
void themeWrite(const QString &name, const QString &text) { writeFile(themeDir() + QLatin1Char('/') + name, text); }
void userShellWrite(const QString &text) { writeFile(QDir::homePath() + QStringLiteral("/.config/omarchy/shell.toml"), text); }
// Replace the theme directory as a whole (new dir built beside it, then renamed over).
void themeSwapDir(const QString &n1, const QString &t1, const QString &n2, const QString &t2)
{
    const QString dir = themeDir();
    const QString fresh = dir + QStringLiteral(".next");
    QDir(fresh).removeRecursively();
    writeFile(fresh + QLatin1Char('/') + n1, t1);
    writeFile(fresh + QLatin1Char('/') + n2, t2);
    QDir(dir + QStringLiteral(".old")).removeRecursively();
    QDir().rename(dir, dir + QStringLiteral(".old"));
    QDir().rename(fresh, dir);
    QDir(dir + QStringLiteral(".old")).removeRecursively();
}
// Omarchy's omarchy-theme-set: stage into current/next-theme, then
// rm -rf current/theme and mv next-theme into its place, then write theme.name.
// The event loop must run between staging and the swap, or the watcher never
// sees the mid-swap state that left OmaEar one theme behind.
QString themeCurrentDir() { return QDir::homePath() + QStringLiteral("/.local/state/omarchy/current"); }
void themeOmarchyStage(const QString &colors, const QString &shell)
{
    const QString next = themeCurrentDir() + QStringLiteral("/next-theme");
    QDir(next).removeRecursively();
    writeFile(next + QStringLiteral("/colors.toml"), colors);
    if (!shell.isEmpty())
        writeFile(next + QStringLiteral("/shell.toml"), shell);
    // A real theme has many generated files, so rm -rf takes long enough for
    // the event loop to run mid-swap (load a missing/partial theme, re-watch,
    // and drop the final mv). Pad both the staged dir and the current one.
    const QString pad = QString(2048, QLatin1Char('x'));
    for (int i = 0; i < 80; ++i) {
        writeFile(next + QStringLiteral("/pad-%1").arg(i), pad);
        writeFile(themeDir() + QStringLiteral("/pad-%1").arg(i), pad);
    }
}
void themeOmarchyCommit()
{
    const QString cur = themeCurrentDir() + QStringLiteral("/theme");
    const QString next = themeCurrentDir() + QStringLiteral("/next-theme");
    QDir(cur).removeRecursively();
    QDir().rename(next, cur);
    writeFile(themeCurrentDir() + QStringLiteral("/theme.name"), QStringLiteral("test-new\n"));
}
// Run the real Omarchy sequence concurrently with the UI event loop: stage
// next-theme (the first watcher event often fires while the old theme is still
// current), wait a short time like omarchy-theme-set's templates step, then
// rm -rf theme and mv next-theme into its place.
void themeOmarchySwapInBackground(const QString &colors, const QString &shell, int delayMs)
{
    auto *thr = QThread::create([colors, shell, delayMs]() {
        themeOmarchyStage(colors, shell);
        if (delayMs > 0)
            QThread::msleep(static_cast<unsigned long>(delayMs));
        themeOmarchyCommit();
    });
    QObject::connect(thr, &QThread::finished, thr, &QObject::deleteLater);
    thr->start();
}
void themeRemove()
{
    QDir(themeDir()).removeRecursively();
    QFile::remove(QDir::homePath() + QStringLiteral("/.config/omarchy/shell.toml"));
}
struct UiTest {
    QQuickWindow *win = nullptr;
    QQmlApplicationEngine *engine = nullptr;
    int fails = 0;
    int dwellMs = qEnvironmentVariableIntValue("OMAEAR_UI_TEST_DWELL");
    QList<std::pair<int, std::function<void()>>> steps;
    QElapsedTimer settleClock;
    bool sawBusy = false;
    int frozenAt = -1;
    QPointF savedTip;

    QVariant eval(const QString &js)
    {
        QQmlExpression e(qmlContext(win), win, js);
        const QVariant v = e.evaluate();
        if (e.hasError())
            fprintf(stderr, "[uitest] eval error: %s -> %s\n", qPrintable(js), qPrintable(e.error().toString()));
        return v.canConvert<QJSValue>() ? v.value<QJSValue>().toVariant() : v;
    }
    QPointF centerOf(const QString &js)
    {
        auto *item = qvariant_cast<QQuickItem *>(eval(js));
        if (!item) {
            fprintf(stderr, "[uitest] no item for %s\n", qPrintable(js));
            return {};
        }
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
    }
    // Hover only: a mouse move to p, no buttons.
    void hover(QPointF p)
    {
        QCursor::setPos(win->mapToGlobal(p).toPoint());
        QMouseEvent move(QEvent::MouseMove, p, win->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(win, &move);
    }
    void contextMenu(QPointF p)
    {
        const QPointF g = win->mapToGlobal(p);
        QCursor::setPos(g.toPoint());
        QContextMenuEvent ev(QContextMenuEvent::Mouse, p.toPoint(), g.toPoint());
        QCoreApplication::sendEvent(win, &ev);
    }
    // Realistic: move there (hover), press, hold ~90 ms (mid-fade), release.
    void click(QPointF p, Qt::MouseButton b)
    {
        const QPointF g = win->mapToGlobal(p);
        QCursor::setPos(g.toPoint()); // menus open at the cursor
        fprintf(stderr, "[uitest] click %s at %.0f,%.0f\n", b == Qt::RightButton ? "right" : "left", p.x(), p.y());
        listPopups();
        QMouseEvent move(QEvent::MouseMove, p, g, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(win, &move);
        // Dwell like a person does (hover tooltips get time to appear), then press, hold, release.
        QPointer<QQuickWindow> w = win;
        QTimer::singleShot(dwellMs, win, [this, w, p, g, b]() {
            if (!w) return;
            listPopups();
            QMouseEvent press(QEvent::MouseButtonPress, p, g, b, b, Qt::NoModifier);
            QCoreApplication::sendEvent(w, &press);
            QTimer::singleShot(90, w, [w, p, g, b]() {
                if (!w) return;
                QMouseEvent release(QEvent::MouseButtonRelease, p, g, b, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(w, &release);
            });
        });
    }
    void listPopups()
    {
        const auto all = engine->rootObjects().constFirst()->findChildren<QObject *>();
        for (QObject *o : all) {
            if (!o->inherits("QQuickPopup"))
                continue;
            if (o->property("visible").toBool())
            {
                QQuickItem *first = nullptr;
                QMetaObject::invokeMethod(o, "itemAt", Q_RETURN_ARG(QQuickItem *, first), Q_ARG(int, 0));
                fprintf(stderr, "[uitest]   visible popup: %s modal=%d opened=%d x=%.0f y=%.0f w=%.0f h=%.0f first=%s\n", o->metaObject()->className(),
                        o->property("modal").toBool(), o->property("opened").toBool(),
                        o->property("x").toDouble(), o->property("y").toDouble(), o->property("width").toDouble(), o->property("height").toDouble(),
                        first ? qPrintable(first->property("text").toString()) : "-");
            }
        }
    }
    // A key press + release delivered to the window (like a real keyboard).
    void key(int k, const QString &text = QString())
    {
        QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier, text);
        QCoreApplication::sendEvent(win, &press);
        QKeyEvent release(QEvent::KeyRelease, k, Qt::NoModifier, text);
        QCoreApplication::sendEvent(win, &release);
    }
    void expect(bool ok, const char *what)
    {
        fprintf(stderr, "[uitest] %s %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++fails;
    }
    // Launch refresh is a singleShot(0) from the Backend constructor, and the
    // release dry-run's empty XDG_CONFIG_HOME has no refresh stamp, so that
    // callback always calls refreshAll(). Sampling busy before the event loop
    // sees that callback reports idle, then the refresh reorders the shelf
    // under the clicks. A 30s cap that continues anyway does the same once a
    // real library outlasts it. Wait until busy is false and the visible show
    // ids plus the first two cover delegates have stayed put for one poll, or
    // fail. Do not start the script either way.
    QString shelfSignature(bool busy, int count)
    {
        QString sig = QString::number(busy) + QLatin1Char('|') + QString::number(count);
        if (busy || count <= 0)
            return sig;
        sig += QLatin1Char('|');
        sig += eval(QStringLiteral(
            "(function(){"
            " var ids = [];"
            " for (var i = 0; i < shelfView.navCount; ++i) ids.push(backend.shows.showIdAt(i));"
            " function box(i) {"
            "   var it = shelfView.coverItemAt(i);"
            "   if (!it || it.width < 1 || it.height < 1) return 'missing';"
            "   return Math.round(it.x) + ',' + Math.round(it.y) + ',' + Math.round(it.width) + ',' + Math.round(it.height);"
            " }"
            " return ids.join(',') + '|' + box(0) + '|' + (shelfView.navCount > 1 ? box(1) : '-');"
            " })()")).toString();
        return sig;
    }
    void failUnsettled(bool busy, int count)
    {
        fprintf(stderr, "[uitest] FAIL shelf did not settle within 150s (busy=%d shows=%d)\n",
                busy, count);
        ++fails;
        fprintf(stderr, "[uitest] FAILED\n");
        QCoreApplication::exit(1);
    }
    // stable counts consecutive matching quiet observations. previous is the last signature.
    void waitSettled(int stable = 0, const QString &previous = QString())
    {
        if (!settleClock.isValid())
            settleClock.start();
        const bool busy = eval("backend.busy").toBool();
        const int count = eval("shelfView.navCount").toInt();
        if (busy && !sawBusy) {
            sawBusy = true;
            fprintf(stderr, "[uitest] launch refresh running (shows=%d)\n", count);
        }
        const QString sig = shelfSignature(busy, count);
        const bool quiet = !busy && !sig.contains(QLatin1String("missing"));
        if (quiet && sig == previous)
            ++stable;
        else
            stable = quiet ? 1 : 0;
        if (stable >= 2) {
            fprintf(stderr, "[uitest] shelf settled (busy=0 shows=%d)%s\n", count,
                    sawBusy ? " after launch refresh" : "");
            runFrom(0);
            return;
        }
        if (settleClock.elapsed() > 150000) {
            failUnsettled(busy, count);
            return;
        }
        // While feeds are in flight, wake sparingly so their replies run. Once
        // busy drops, poll often enough to see the post-reset layout, and
        // start the script on the next unchanged sample rather than after a
        // fixed pause.
        const int delay = busy ? 200 : 50;
        QTimer::singleShot(delay, win, [this, stable, sig]() { waitSettled(stable, sig); });
    }
    void run(int i)
    {
        if (i == 0) {
            // Queued behind Backend's own singleShot(0) launch refresh.
            QTimer::singleShot(0, win, [this]() { waitSettled(); });
            return;
        }
        runFrom(i);
    }
    void runFrom(int i)
    {
        if (i >= steps.size()) {
            fprintf(stderr, "[uitest] %s\n", fails ? "FAILED" : "ALL PASS");
            QCoreApplication::exit(fails ? 1 : 0);
            return;
        }
        QTimer::singleShot(steps[i].first, win, [this, i]() { steps[i].second(); runFrom(i + 1); });
    }
};
}

void startUiTest(QQmlApplicationEngine &engine)
{
    auto *t = new UiTest;
    t->engine = &engine;
    t->win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    t->win->resize(1400, 900);
    QPointF row;
    // OMAEAR_UI_TEST_SHOTS=<dir>: grab the dialogs, the player bar (autoplay on
    // and off), the shelf (gallery and list), Now Playing, the episode,
    // queue, show, Explore and Search pages into <dir> for design review. Pair it with
    // OMAEAR_ROUNDING=<R> to pin the corner radius.
    const QString shots = qEnvironmentVariable("OMAEAR_UI_TEST_SHOTS");
    if (!shots.isEmpty()) {
        QDir().mkpath(shots);
        const QString r = QStringLiteral("-r") + QString::number(t->eval("theme.rounding").toInt());
        auto grab = [t, shots, r](const char *name) {
            const QString path = shots + QLatin1Char('/') + QLatin1String(name) + r + QStringLiteral(".png");
            t->expect(t->win->grabWindow().save(path), name);
        };
        t->steps = {
            {2500, [grab]() { grab("shelf"); }},
            {200, [t]() { t->eval("backend.setShelfView('grid')"); }},
            {900, [grab]() { grab("shelf-gallery"); }},
            {200, [t]() { t->eval("backend.setShelfView('list')"); }},
            {1200, [grab]() { grab("shelf-list"); }},
            {200, [t]() { t->hover(t->centerOf("shelfView.coverItemAt(1)")); }},
            {700, [grab]() { grab("row-highlight-shelf-list"); }},
            {200, [t]() { t->hover(QPointF(2, 2)); t->eval("backend.setShelfView('grid')"); }},
            {200, [t]() { t->eval("win.confirmUnsubscribe(backend.shows.showIdAt(0), backend.shows.titleAt ? backend.shows.titleAt(0) : 'this podcast')"); }},
            {700, [grab]() { grab("unsubscribe"); }},
            {200, [t]() { t->eval("win.closeModals(); win.confirmUnsubscribeAll()"); }},
            {700, [grab]() { grab("unsubscribe-all-step1"); }},
            {200, [t]() { t->eval("dialog.accepted()"); }},
            {700, [t, grab]() {
                t->expect(t->eval("confirmUnsubAll2 && dialog.selectedIndex === 0").toBool(), "step 2 starts on Cancel");
                t->expect(t->eval("dialog.message === 'Unsubscribe from all ' + unsubAllCount + (unsubAllCount === 1 ? ' podcast?' : ' podcasts?')"
                                  " && dialog.detail === \"This can't be undone.\""
                                  " && dialog.actionLabel === 'Unsubscribe from all (' + unsubAllCount + ')'").toBool(),
                          "step 2 question and button carry the count");
                grab("unsubscribe-all-step2");
            }},
            {200, [t]() { t->eval("win.closeModals(); feedField.text = ''; win.addOpen = true"); }},
            {700, [grab]() { grab("add-feed"); }},
            {200, [t]() { t->eval("win.closeModals(); if (!backend.queueAutoplay) backend.toggleQueueAutoplay()"); }},
            {700, [grab]() { grab("playerbar-autoplay-on"); }},
            {200, [t]() { t->eval("backend.toggleQueueAutoplay()"); }},
            {700, [grab]() { grab("playerbar-autoplay-off"); }},
            {200, [t]() { t->eval("backend.toggleQueueAutoplay(); win.openNowPlayingPage()"); }},
            {1200, [grab]() { grab("now-playing"); }},
            {200, [t]() { t->eval("win.openEpisodePage(backend.playerEpisodeId)"); }},
            {1200, [grab]() { grab("episode"); }},
            {200, [t]() { t->eval("win.openQueuePage()"); }},
            {1200, [t, grab]() { t->expect(t->eval("pageKind").toString() == "queue", "queue page opened"); grab("queue"); }},
            {200, [t]() { t->hover(t->centerOf("queuePage.rowItemAt(1)")); }},
            {700, [grab]() { grab("row-highlight-queue"); }},
            {200, [t]() { t->hover(QPointF(2, 2)); }},
            {200, [t]() { t->eval("win.openShowPage(backend.shows.showIdAt(0))"); }},
            {1500, [grab]() { grab("show"); }},
            {200, [t]() { t->eval("win.openExplorePage()"); }},
            {1500, [grab]() { grab("explore"); }},
            {200, [t]() { t->eval("win.openSearchPage()"); }},
            {1200, [grab]() { grab("search"); }},
        };
        t->run(0);
        return;
    }
    // OMAEAR_UI_TEST_MOTION=<dir>: frame strips of the motion try-out (keyboard ring
    // gliding one cover right, then a cover lifting on hover). Pair with OMAEAR_ROUNDING.
    const QString motion = qEnvironmentVariable("OMAEAR_UI_TEST_MOTION");
    if (!motion.isEmpty()) {
        QDir().mkpath(motion);
        const QString r = QStringLiteral("-r") + QString::number(t->eval("theme.rounding").toInt());
        auto grab = [t, motion, r](const QString &name) {
            const QString path = motion + QLatin1Char('/') + name + r + QStringLiteral(".png");
            t->expect(t->win->grabWindow().save(path), qPrintable(name));
        };
        t->steps = {
            {2500, [t]() { t->eval("if (!backend.motionTryout) backend.toggleMotionTryout(); backend.setShelfView('grid');"
                                   " shelfView.kbdRing = true; shelfView.kbdIndex = 0"); }},
            {900, [grab]() { grab(QStringLiteral("ring-0ms")); }},
            {0, [t]() { t->eval("shelfView.kbdIndex = 1"); }},
            {40, [grab]() { grab(QStringLiteral("ring-40ms")); }},
            {40, [grab]() { grab(QStringLiteral("ring-80ms")); }},
            {80, [grab]() { grab(QStringLiteral("ring-160ms")); }},
            {200, [t]() { t->eval("shelfView.kbdRing = false"); t->hover(t->centerOf("shelfView.coverItemAt(2)")); }},
            {40, [grab]() { grab(QStringLiteral("lift-40ms")); }},
            {40, [grab]() { grab(QStringLiteral("lift-80ms")); }},
            {120, [grab]() { grab(QStringLiteral("lift-200ms")); }},
            {0, [t]() { t->hover(QPointF(2, 2)); }},
            {50, [grab]() { grab(QStringLiteral("settle-50ms")); }},
            {150, [grab]() { grab(QStringLiteral("settle-200ms")); }},
        };
        t->run(0);
        return;
    }
    // OMAEAR_UI_TEST_NAV=1: input mode (keyboard vs mouse) and absolute grid wrap.
    // OMAEAR_UI_TEST_FEEDS=<dir of .xml feeds> (tests/nav-feeds): added via file:// on start;
    // the last one has no episodes. Run with a throwaway XDG library.
    if (qEnvironmentVariableIntValue("OMAEAR_UI_TEST_NAV") == 1) {
        const QString feeds = qEnvironmentVariable("OMAEAR_UI_TEST_FEEDS");
        // Grid math on a stand-in grid: 7 items, 3 columns (rows 0-2, 3-5, 6).
        auto gk = [t](int n, int c, int from, const char *k, bool full = false) {
            return t->eval(QStringLiteral("(function(){ var keep = win.gridWrapFull;"
                " win.gridWrapFull = %5;"
                " var g = { navCount: %1, navColumns: %2, kbdIndex: %3, setNavIndex: function(j) { this.kbdIndex = j } };"
                " win.navGridKey(g, Qt.%4); win.gridWrapFull = keep; return g.kbdIndex })()")
                .arg(n).arg(c).arg(from).arg(QLatin1String(k)).arg(full ? "true" : "false")).toInt();
        };
        auto wantEp = std::make_shared<qint64>(0);
        t->steps = {
            {500, [t, feeds]() {
                int delay = 0;
                for (const QString &f : QDir(feeds).entryList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name)) {
                    QTimer::singleShot(delay, t->win, [t, feeds, f]() {
                        t->eval(QStringLiteral("backend.addFeed('file://%1/%2')").arg(feeds, f));
                    });
                    delay += 700;
                }
            }},
            {4000, [t, gk]() {
                fprintf(stderr, "[uitest] status=%s shows=%d busy=%d\n", qPrintable(t->eval("backend.status").toString()),
                        t->eval("shelfView.navCount").toInt(), t->eval("backend.busy").toBool());
                t->expect(gk(7, 3, 4, "Key_Down") == 1, "rows: Down past the bottom of column 1 wraps to its top (no clamp)");
                t->expect(gk(7, 3, 1, "Key_Up") == 4, "rows: Up past the top of column 1 wraps to its own bottom, not the last item");
                t->expect(gk(7, 3, 0, "Key_Up") == 6, "rows: Up from the top of column 0 wraps to the short last row");
                t->expect(gk(7, 3, 6, "Key_Down") == 0, "rows: Down from the short last row wraps to the top of column 0");
                t->expect(gk(7, 3, 2, "Key_Down") == 5 && gk(7, 3, 5, "Key_Down") == 2, "rows: column 2 cycles 2 -> 5 -> 2");
                t->expect(gk(7, 3, 5, "Key_Right") == 3 && gk(7, 3, 3, "Key_Left") == 5, "rows: Left/Right wrap within the row");
                t->expect(gk(7, 3, 6, "Key_Right") == 6, "rows: a one-item row stays put on Left/Right");
                t->expect(gk(7, 3, 4, "Key_Down", true) == 2, "full mode unchanged: Down past column 1's bottom goes to the top of column 2");
                t->expect(t->eval("shelfView.navCount >= 2").toBool(), "test library has at least 2 shows");
                t->expect(!t->eval("win.keyboardMode").toBool(), "starts in mouse mode");
                t->expect(!t->eval("shelfView.kbdRing").toBool(), "mouse mode: no key ring on the shelf");
                t->key(Qt::Key_Down);
            }},
            {300, [t]() {
                t->expect(t->eval("win.keyboardMode").toBool(), "a key press switches to keyboard mode");
                t->expect(t->eval("shelfView.kbdRing").toBool(), "keyboard mode: ring shows on the shelf");
                t->eval("win.openShowPage(backend.shows.showIdAt(0))");
            }},
            {1500, [t]() {
                t->expect(t->eval("pageKind").toString() == "show", "show page opened");
                t->expect(t->eval("activeShow().navCount > 0").toBool(), "show 0 has episodes");
                t->expect(t->eval("win.navArea === 'grid' && activeShow().kbdIndex === 0 && activeShow().kbdCol === 0"
                                  " && activeShow().kbdRing").toBool(), "keyboard mode: Episodes starts on the first episode's cover");
                t->key(Qt::Key_Down);
            }},
            {300, [t]() {
                t->expect(t->eval("activeShow().kbdIndex === 1 || activeShow().navCount === 1").toBool(), "first key on a fresh page moves straight away");
                t->key(Qt::Key_Escape);
            }},
            {800, [t]() {
                t->eval("win.openShowPage(backend.shows.showIdAt(shelfView.navCount - 1))");
            }},
            {1500, [t]() {
                t->expect(t->eval("activeShow().navCount === 0").toBool(), "last show has no episodes");
                t->expect(t->eval("win.navArea === 'top' && win.navBarIndex('top') === 0 && activeShow().backItem.kbdFocus").toBool(),
                          "keyboard mode, no episodes: focus on Back");
                t->hover(QPointF(300, 300));
            }},
            {100, [t]() { t->hover(QPointF(340, 330)); }},
            {300, [t]() {
                t->expect(!t->eval("win.keyboardMode").toBool(), "a real mouse move switches to mouse mode");
                t->expect(!t->eval("activeShow().backItem.kbdFocus").toBool(), "mouse mode: ring hidden");
                t->eval("win.back(); win.openShowPage(backend.shows.showIdAt(0))");
            }},
            {1500, [t]() {
                t->expect(!t->eval("activeShow().kbdRing").toBool() && !t->eval("win.navShown").toBool(),
                          "mouse mode: entering a page shows no key ring");
                // Info open: the page behind gets no hover highlight.
                t->eval("helpOpen = true");
                t->hover(QPointF(5, 5));
                t->hover(t->centerOf("activeShow().rowItemAt(0)"));
            }},
            {300, [t]() {
                t->expect(t->eval("activeShow().hoverRaw === -1").toBool(), "Info open: hovering the page behind highlights nothing");
                t->eval("helpOpen = false");
                t->hover(QPointF(5, 5));
                t->hover(t->centerOf("activeShow().rowItemAt(0)"));
            }},
            {300, [t]() {
                t->expect(t->eval("activeShow().hoverRaw === 0").toBool(), "Info closed: the same hover highlights the row again");
                t->key(Qt::Key_Down);
            }},
            {300, [t]() {
                t->expect(t->eval("win.keyboardMode && activeShow().kbdRing").toBool(), "key press after mouse: ring back");
                // Issue A: a library refresh (play/pause re-emits openShowChanged) must not
                // move focus from the cover to the text column.
                t->eval("win.navArea = 'grid'; activeShow().kbdCol = 0; backend.openShowChanged()");
                t->expect(t->eval("activeShow().kbdCol === 0").toBool(), "refresh keeps focus on the cover (Enter no longer jumps right)");
                // Enter acts on the focused episode by id, even if the row index went stale.
                t->eval("var s = activeShow(); s.kbdCol = 1; s.kbdEpisodeId = s.navCount > 1 ? (s.episodeModel !== null ? s.episodeModel : backend.episodes).episodeIdAt(1) : 0");
            }},
            {200, [t, wantEp]() {
                *wantEp = t->eval("activeShow().kbdEpisodeId").toLongLong();
                const qint64 staleEp = t->eval("(activeShow().episodeModel !== null ? activeShow().episodeModel : backend.episodes).episodeIdAt(0)").toLongLong();
                t->expect(*wantEp != 0 && *wantEp != staleEp, "nav fixture has distinct row 0 and row 1 episodes");
                if (*wantEp != 0) {
                    t->eval("activeShow().kbdIndex = 0; activeShow().openNavItem()");
                }
            }},
            {800, [t, wantEp]() {
                t->expect(t->eval("backend.openEpisodeId").toLongLong() == *wantEp
                          && t->eval("pageKind").toString() == "episode",
                          "Enter opens the episode by id, not by a stale row");
                t->eval("win.openExplorePage()");
            }},
            {1200, [t]() {
                // Issue C: Find Tab order, wrapping.
                t->eval("win.keyboardMode = true; win.navShown = true; win.navArea = 'top'; win.navSetBar('top', 0)");
                QStringList seen;
                for (int i = 0; i < 6; ++i) {
                    seen << t->eval("win.navArea").toString();
                    t->eval("win.navStep(1)");
                }
                const QString got = seen.join(QLatin1Char(','));
                fprintf(stderr, "[uitest] find tab order: %s\n", qPrintable(got));
                const bool info = t->eval("explorePage.infoItem.visible").toBool();
                const bool grid = t->eval("explorePage.navCount > 0").toBool();
                QStringList cyc = {QStringLiteral("top"), QStringLiteral("search"), QStringLiteral("region")};
                if (info) cyc << QStringLiteral("info");
                if (grid) cyc << QStringLiteral("grid");
                QStringList exp;
                for (int i = 0; i < 6; ++i) exp << cyc.at(i % cyc.size());
                t->expect(got == exp.join(QLatin1Char(',')), "Find: Tab walks back, search, region, info, results and wraps");
                t->eval("win.navArea = 'search'; win.navStep(-1)");
                t->expect(t->eval("win.navArea").toString() == "top", "Find: Shift+Tab from search goes back to Back");
                // Kept covers: RAM-sized budget, and a force refresh drops them at once.
                const double avail = t->eval("backend.memAvailable()").toDouble();
                const double total = t->eval("backend.memTotal()").toDouble();
                const double budget = t->eval("explorePage.coverBudget()").toDouble();
                fprintf(stderr, "[uitest] meminfo avail=%.0f total=%.0f cover budget=%.0f\n", avail, total, budget);
                const double want = avail < total * 0.10 ? 0 : qBound(8.0 * 1048576, avail * 0.02, 32.0 * 1048576);
                t->expect(avail > 0 && total >= avail && budget == want, "Find: kept-covers budget = clamp(2% MemAvailable, 8 MB, 32 MB)");
                const char *seed = "explorePage.heldCovers = [{ s: 'file:///nonexistent-a.jpg', w: 32, h: 32 }, { s: 'file:///nonexistent-b.jpg', w: 32, h: 32 }]; explorePage.heldCovers.length";
                const bool seeded = t->eval(seed).toInt() == 2;
                t->eval("backend.refreshAll(true)");
                t->expect(seeded && t->eval("explorePage.heldCovers.length").toInt() == 0, "Find: force refresh (all) drops the kept previous-region covers");
                t->eval(seed);
                t->eval("backend.refreshOpenShow(true)");
                t->expect(t->eval("explorePage.heldCovers.length").toInt() == 0, "Find: force refresh (open show) drops the kept covers too");
                // Explore like the Shelf: seeded results (no network here), then the same keys,
                // ring, lift and sizing as the Shelf. Four columns pinned so rows are predictable.
                seedExplore(*t->engine, 12);
                {
                    // Tile 11's cover is missing on the first fetch and back 0.3 s later:
                    // the tile must retry and show it, not keep the letter.
                    const QString seed = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/explore-seed/seed-11.png");
                    QFile::rename(seed, seed + QStringLiteral(".off"));
                    QTimer::singleShot(300, t->win, [seed]() { QFile::rename(seed + QStringLiteral(".off"), seed); });
                    QTimer::singleShot(2600, t->win, [t]() {
                        t->expect(t->eval("explorePage.tileItemAt(11) && explorePage.tileItemAt(11).coverArt.status === Image.Ready").toBool(),
                                  "Explore: a cover that failed once retries and shows");
                    });
                }
                t->eval("backend.setShelfView('gallery'); backend.setShelfColumns(4)");
            }},
            {400, [t]() {
                t->expect(t->eval("explorePage.navCount === 12").toBool(), "Explore: seeded results show 12 tiles");
                t->expect(t->eval("explorePage.columns === 4 && shelfView.columns === 4").toBool(),
                          "Explore: follows the Shelf's column setting");
                t->expect(t->eval("Math.abs(explorePage.coverSize - shelfView.coverSize) < 0.5").toBool(),
                          "Explore: covers have the Shelf's size at the same column count");
                t->eval("win.keyboardMode = true; win.navShown = true; win.navEnter(win.navFind(win.navAreas(), 'grid'), 'first')");
                t->expect(t->eval("win.navArea === 'grid' && explorePage.kbdRing && explorePage.kbdIndex === 0").toBool(),
                          "Explore: results are a grid zone with the ring on the first tile");
                t->expect(!t->eval("backend.motionTryout").toBool(),
                          "Navigation animation defaults off");
                t->expect(t->eval("!explorePage.glideRingItem.visible && explorePage.tileItemAt(0).keyRing.visible").toBool(),
                          "Explore: default off -> static ring on the ringed tile");
                t->key(Qt::Key_Right);
                const bool right = t->eval("explorePage.kbdIndex === 1").toBool();
                t->key(Qt::Key_Right);
                t->key(Qt::Key_Down);
                const bool down = t->eval("explorePage.kbdIndex === 6").toBool();
                t->key(Qt::Key_Up);
                const bool up = t->eval("explorePage.kbdIndex === 2").toBool();
                t->key(Qt::Key_End);
                const bool end = t->eval("explorePage.kbdIndex === 11").toBool();
                t->key(Qt::Key_Home);
                const bool home = t->eval("explorePage.kbdIndex === 0").toBool();
                t->key(Qt::Key_Left);
                const bool wrap = t->eval("explorePage.kbdIndex === 3").toBool();
                // h/j/k/l stay typing on Find: any printable key goes to the search field.
                t->expect(right && down && up && end && home && wrap,
                          "Explore keys: arrows, Home/End and the row wrap work like the Shelf");
                t->expect(t->eval("explorePage.tileItemAt(3).lifted && !explorePage.tileItemAt(2).lifted").toBool(),
                          "Explore: only the ringed tile lifts");
                t->eval("win.keyRepeating = true");
                t->expect(t->eval("!explorePage.tileItemAt(3).lifted").toBool(), "Explore: no lift while a key auto-repeats");
                t->eval("win.keyRepeating = false");
                t->key(Qt::Key_Menu);
            }},
            {400, [t]() {
                t->expect(t->eval("explorePage.resultMenuOpen").toBool(), "Explore: the menu key opens the ringed tile's menu");
                t->key(Qt::Key_Escape);
            }},
            {400, [t]() {
                t->expect(!t->eval("explorePage.resultMenuOpen").toBool() && t->eval("win.navArea === 'grid'").toBool(), "Explore: Esc closes the menu and the ring stays on the grid");
                t->key(Qt::Key_Return);
            }},
            {400, [t]() {
                t->expect(t->eval("explore.previewOpen").toBool(), "Explore: Enter opens the ringed podcast");
                t->key(Qt::Key_Escape);
            }},
            {400, [t]() {
                t->expect(!t->eval("explore.previewOpen").toBool(), "Explore: Esc closes the preview");
                // Mouse: hover = ring + lift, no shade; the Subscribe badge keeps the hover.
                t->hover(QPointF(5, 5));
                t->hover(t->centerOf("explorePage.tileItemAt(5).coverArt"));
            }},
            {400, [t]() {
                t->expect(t->eval("explorePage.hoverIndex === 5 && explorePage.kbdIndex === 5 && explorePage.ringShown").toBool(),
                          "Explore: hover moves the key focus to the tile under the pointer");
                t->expect(t->eval("explorePage.tileItemAt(5).lifted && explorePage.tileItemAt(5).coverScale > 1.02").toBool(),
                          "Explore: the hovered cover lifts");
                t->hover(t->centerOf("explorePage.tileItemAt(6).badgeItem"));
            }},
            {400, [t]() {
                t->expect(t->eval("explorePage.hoverIndex === 6 && explorePage.tileItemAt(6).lifted").toBool(),
                          "Explore: hovering the Subscribe badge keeps the lift");
                // Navigation animation: gliding ring on, static ring in the tile off; and back.
                if (!t->eval("backend.motionTryout").toBool())
                    t->eval("backend.toggleMotionTryout()");
                t->expect(t->eval("explorePage.glideRingItem.visible && !explorePage.tileItemAt(6).keyRing.visible").toBool(),
                          "Explore: Navigation animation on -> one gliding ring");
                t->hover(t->centerOf("explorePage.tileItemAt(5).coverArt"));
            }},
            {200, [t]() {
                t->expect(t->eval("explorePage.kbdIndex === 5 && explorePage.glideRingItem.visible").toBool(),
                          "Explore: ring settled on tile 5 with Navigation animation on");
                t->hover(t->centerOf("explorePage.tileItemAt(6).coverArt"));
                t->expect(t->eval(
                              "(function(){"
                              "  var r = explorePage.glideRingItem, w = explorePage.cellWidth, s = explorePage.coverSize, c = explorePage.columns;"
                              "  function xAt(i){ var col = i % Math.max(1, c); return col * w + (w - s) / 2 - 4; }"
                              "  return r.visible && r.x !== xAt(6);"
                              "})()").toBool(),
                          "Explore: Navigation animation on -> ring glides to the next tile");
                t->eval("backend.toggleMotionTryout()");
                t->expect(t->eval("!explorePage.glideRingItem.visible && explorePage.tileItemAt(6).keyRing.visible").toBool(),
                          "Explore: Navigation animation off -> static ring on the tile");
                t->eval("backend.toggleMotionTryout()");
                // Sizing shares the Shelf's setting (Ctrl+wheel arrives as zoomFromWheel).
                t->eval("win.zoomFromWheel(120)");
                t->expect(t->eval("backend.shelfColumns === 3 && explorePage.columns === 3 && shelfView.columns === 3").toBool(),
                          "Explore: Ctrl+wheel up zooms in (fewer columns), like the Shelf");
                t->eval("win.zoomFromWheel(-240)");
                t->expect(t->eval("backend.shelfColumns === 5 && explorePage.columns === 5").toBool(),
                          "Explore: Ctrl+wheel down zooms out");
                t->eval("explore.openPreview(0)");
            }},
            {300, [t]() {
                t->expect(!t->eval("win.zoomFromWheel(120)").toBool() && t->eval("backend.shelfColumns === 5").toBool(),
                          "Explore: Ctrl+wheel does nothing while the preview card is open");
                t->eval("explore.closePreview(); backend.setShelfColumns(4)");
                t->eval("win.keyboardMode = true; win.navShown = true; win.navEnter(win.navFind(win.navAreas(), 'region'), 'first'); explorePage.regionItem.clicked()");
            }},
            {200, [t]() {
                t->expect(t->eval("explorePage.regionOpen").toBool(),
                          "Explore: region picker opened from keyboard");
                t->key(Qt::Key_Escape);
            }},
            {200, [t]() {
                t->expect(t->eval("!explorePage.regionOpen && win.navArea === 'region' && win.navShown && explorePage.regionItem.kbdFocus").toBool(),
                          "Explore: closing region picker keeps keyboard ring on the flag");
            }},
        };
        t->run(0);
        return;
    }
    // OMAEAR_UI_TEST_EXPLORE_SHOTS=<dir>: offline Explore (seeded results) in four
    // states: plain, key ring, mouse hover, three columns. Before/after pictures.
    const QString exploreShots = qEnvironmentVariable("OMAEAR_UI_TEST_EXPLORE_SHOTS");
    if (!exploreShots.isEmpty()) {
        QDir().mkpath(exploreShots);
        auto grab = [t, exploreShots](const char *name) {
            t->expect(t->win->grabWindow().save(exploreShots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png")), name);
        };
        t->steps = {
            {500, [t]() { t->eval("backend.setShelfColumns(6); win.openExplorePage()"); }},
            {800, [t]() { seedExplore(*t->engine, 24); }},
            {1200, [grab]() { grab("explore-plain"); }},
            {100, [t]() {
                t->eval("win.keyboardMode = true; win.navShown = true; win.navArea = 'grid'; explorePage.setNavIndex(2); win.navRefreshRing()");
            }},
            {700, [grab]() { grab("explore-key-ring"); }},
            {100, [t]() { t->hover(QPointF(5, 5)); t->hover(t->centerOf("explorePage.tileItemAt(4).coverArt")); }},
            {700, [grab]() { grab("explore-hover"); }},
            {100, [t]() { t->hover(QPointF(5, 5)); t->eval("backend.setShelfColumns(3)"); }},
            {900, [grab]() { grab("explore-3-columns"); }},
        };
        t->run(0);
        return;
    }
    // The show page's refresh/stop button and the first visible cover warning.
#define SHOW_REFRESH_JS "(function(){ function find(it){ if (!it) return null;" \
    " if (it.objectName === 'showRefresh' && it.visible) return it;" \
    " for (var k = 0; k < it.children.length; ++k) { var f = find(it.children[k]); if (f) return f; } return null; }" \
    " return find(win.contentItem); })()"
#define WARNING_JS "(function(){ function find(it){ if (!it) return null;" \
    " if (it.reason !== undefined && it.visible) return it;" \
    " for (var k = 0; k < it.children.length; ++k) { var f = find(it.children[k]); if (f) return f; } return null; }" \
    " for (var i = 0; i < shelfView.navCount; ++i) { var w = find(shelfView.coverItemAt(i)); if (w) return w; }" \
    " return null; })()"
    // OMAEAR_UI_TEST_REFRESH_SHOTS=<dir>: refresh-all UX shots against a local
    // fixture server (OMAEAR_UI_TEST_REFRESH_CTL=http://127.0.0.1:<port>, which
    // holds the slow feeds until /_release and fails /bad until /_fixbad). The
    // library is seeded by the caller. Starts mid launch-refresh, so it does not
    // wait for the shelf to settle. Not part of the gate.
    const QString refreshShots = qEnvironmentVariable("OMAEAR_UI_TEST_REFRESH_SHOTS");
    if (!refreshShots.isEmpty()) {
        QDir().mkpath(refreshShots);
        const QString ctlBase = qEnvironmentVariable("OMAEAR_UI_TEST_REFRESH_CTL");
        auto *ctlNet = new QNetworkAccessManager(t->win);
        auto ctl = [ctlNet, ctlBase](const char *what) {
            QNetworkReply *reply = ctlNet->get(QNetworkRequest(QUrl(ctlBase + QLatin1String(what))));
            QObject::connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        };
        auto grab = [t, refreshShots](const char *name) {
            const QImage img = t->win->grabWindow();
            t->expect(img.save(refreshShots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png")), name);
            // Close-ups: the pill and the toolbar refresh button.
            auto crop = [&](const QString &js, const char *suffix, int pad, int zoom = 1) {
                auto *item = qvariant_cast<QQuickItem *>(t->eval(js));
                if (!item || !item->isVisible())
                    return;
                const QPointF tl = item->mapToScene(QPointF(0, 0));
                const int x = qMax(0, int(tl.x()) - pad), y = qMax(0, int(tl.y()) - pad);
                const int w = qMin(img.width() - x, int(item->width()) + pad * 2);
                const int h = qMin(img.height() - y, int(item->height()) + pad * 2);
                QImage part = img.copy(x, y, w, h);
                if (zoom > 1)
                    part = part.scaled(w * zoom, h * zoom, Qt::IgnoreAspectRatio, Qt::FastTransformation);
                part.save(refreshShots + QLatin1Char('/') + QLatin1String(name) + QLatin1String(suffix));
            };
            crop(QStringLiteral("statusPill"), "-pill.png", 24);
            crop(QStringLiteral("shelfView.navItems()[1]"), "-toolbar.png", 40);
            crop(QStringLiteral("shelfView.navItems()[1]"), "-toolbar-x6.png", 4, 6);
            crop(QStringLiteral(SHOW_REFRESH_JS), "-showbutton-x6.png", 4, 6);
            crop(QStringLiteral(WARNING_JS), "-badge-x6.png", 6, 6);
        };
        auto state = [t](const char *label) {
            const QString button = QStringLiteral("(shelfView.navItems()[1] || {})");
            fprintf(stderr, "[uitest] %s: busy=%d pill=%d status='%s' btnBusy=%s glyphDim=%s tip='%s'\n", label,
                    t->eval("backend.busy").toBool(),
                    t->eval("statusPill.visible").toBool(), qPrintable(t->eval("backend.status").toString()),
                    qPrintable(t->eval(QStringLiteral("String(%1.busy)").arg(button)).toString()),
                    qPrintable(t->eval(QStringLiteral("String(%1.effectiveGlyph.toString() === theme.muted.toString())").arg(button)).toString()),
                    qPrintable(t->eval(QStringLiteral("String(%1.tip)").arg(button)).toString()));
        };
        const QString warning = QStringLiteral(WARNING_JS);
        const QString showButton = QStringLiteral(SHOW_REFRESH_JS);
        t->steps = {
            {1500, [t, grab, state]() {
                state("launch running");
                t->expect(t->eval("backend.busy && statusPill.visible"
                                  " && backend.status === 'Updating 7 of 9 podcasts · 1 failed'"
                                  " && statusPill.jobBusy && !statusPill.jobError"
                                  " && statusPill.jobColor.toString() === theme.accent.toString()").toBool(),
                          "launch refresh: progress pill with count and failed count, busy look");
                t->expect(t->eval("shelfView.navItems()[1].busy === true"
                                  " && shelfView.navItems()[1].icon.source.toString().indexOf('view-refresh-symbolic.svg') >= 0"
                                  " && shelfView.navItems()[1].effectiveGlyph.toString() === theme.muted.toString()").toBool(),
                          "launch refresh: toolbar Refresh keeps a dimmed refresh glyph");
                grab("launch-running");
            }},
            {100, [ctl]() { ctl("/_release"); }},
            {1500, [t, grab, state, warning]() {
                state("launch end");
                t->expect(t->eval("!backend.busy && statusPill.visible && backend.status === 'Updated 8 · 1 failed'").toBool(),
                          "launch refresh: same end pill as a manual refresh (Updated 8 · 1 failed)");
                t->expect(t->eval(warning + QStringLiteral(" !== null")).toBool(), "failed show has a cover warning");
                grab("launch-end-failed");
            }},
            {100, [t, warning]() { t->hover(t->centerOf(warning)); }},
            {900, [t, grab, warning]() {
                t->expect(t->eval(warning + QStringLiteral(".hovered === true")).toBool(), "warning hovered");
                t->expect(t->eval(warning + QStringLiteral(".reason === \"Couldn't refresh — feed not found\"")).toBool(),
                          "badge tooltip: Couldn't refresh — feed not found");
                fprintf(stderr, "[uitest] badge reason: %s\n", qPrintable(t->eval(warning + QStringLiteral(".reason")).toString()));
                t->expect(t->eval(warning + QStringLiteral(".radius === (theme.rounding > 0 ? Math.min(Math.round(theme.rButton * (")
                                  + warning + QStringLiteral(".size / (22 * theme.textScale))), Math.round(")
                                  + warning + QStringLiteral(".size / 2)) : 0)")).toBool(),
                          "badge: square at rounding 0, follows the counter radius above");
                grab("cover-warning-hover");
            }},
            {100, [t, ctl]() { t->hover(QPointF(5, 5)); ctl("/_holdall"); }},
            {300, [t]() { t->eval("backend.refreshAll(false)"); }},
            {500, [t, grab, state]() {
                state("early run");
                t->expect(t->eval("backend.busy && statusPill.visible && backend.status === 'Updating podcasts…'"
                                  " && statusPill.jobBusy && !statusPill.jobError"
                                  " && statusIcon.rotation === 0").toBool(),
                          "early run: Updating podcasts… (no 0 of N), busy look, still icon");
                grab("early-run");
            }},
            {100, [ctl]() { ctl("/_release"); }},
            {1200, [t, grab, state]() {
                state("manual running");
                t->expect(t->eval("backend.busy && statusPill.visible"
                                  " && backend.status === 'Updating 7 of 9 podcasts · 1 failed'").toBool(),
                          "manual refresh: count pill with failed count");
                t->expect(t->eval("statusPill.jobBusy && !statusPill.jobError"
                                  " && statusPill.jobColor.toString() === theme.accent.toString()"
                                  " && statusPill.border.color.toString() === theme.border.toString()").toBool(),
                          "mid-run with failures keeps the calm busy look");
                t->expect(t->eval("shelfView.navItems()[1].busy === true"
                                  " && shelfView.navItems()[1].icon.source.toString().indexOf('view-refresh-symbolic.svg') >= 0"
                                  " && shelfView.navItems()[1].effectiveGlyph.toString() === theme.muted.toString()"
                                  " && Math.abs(shelfView.navItems()[1].width - Math.max(36 * theme.textScale, shelfView.navItems()[1].implicitWidth)) < 0.5"
                                  " && Math.abs(shelfView.navItems()[1].height - 36 * theme.textScale) < 0.5"
                                  " && !shelfView.navItems()[1].busyMarkItem.visible"
                                  " && !shelfView.navItems()[1].tipItem.visible").toBool(),
                          "toolbar keeps a dimmed refresh glyph, fixed size, no Braille");
                grab("manual-running");
            }},
            {100, [t]() { t->click(t->centerOf(QStringLiteral("shelfView.navItems()[1]")), Qt::LeftButton); }},
            {350 + t->dwellMs, [t]() {
                t->expect(t->eval("backend.busy === true").toBool(),
                          "toolbar click is absorbed while refresh is running");
            }},
            {100, [t]() { t->eval("backend.stopRefresh()"); }},
            {350 + t->dwellMs, [t, grab, state]() {
                state("stopped");
                t->expect(t->eval("!backend.busy && backend.status === 'Stopped, 6 of 9 updated · 1 failed'").toBool(),
                          "stopRefresh() ended the run");
                t->expect(t->eval("statusPill.jobError && statusPill.jobColor.toString() === theme.urgent.toString()").toBool(),
                          "ended run with failures is red");
                grab("stopped");
            }},
            {100, [t, ctl]() { ctl("/_fixbad"); ctl("/_nohold"); }},
            {300, [t]() { t->eval("backend.refreshAll(false)"); }},
            {2000, [t, grab, state, warning]() {
                state("all ok");
                t->expect(t->eval("!backend.busy && backend.status === 'All podcasts updated.'").toBool(),
                          "clean run: All podcasts updated.");
                t->expect(t->eval(warning + QStringLiteral(" === null")).toBool(), "warning cleared by a good refresh");
                grab("all-updated");
            }},
            {100, [ctl]() { ctl("/_hold"); }},
            {300, [t]() {
                // A slow show, so its own refresh is still running for the shot.
                t->eval("(function(){ for (var i = 0; i < shelfView.navCount; ++i) {"
                        " var it = shelfView.coverItemAt(i);"
                        " if (it && it.navTitle === 'Long Wave Radio') { win.openShowPage(backend.shows.showIdAt(i)); return; } } })()");
            }},
            {900, [t, grab, showButton]() {
                t->expect(t->eval(showButton + QStringLiteral(".busy === false")
                                  + QStringLiteral(" && ") + showButton + QStringLiteral(".icon.source.toString().indexOf('view-refresh-symbolic.svg') >= 0")
                                  + QStringLiteral(" && ") + showButton + QStringLiteral(".effectiveGlyph.toString() === theme.foreground.toString()")).toBool(),
                          "show page: refresh while idle");
                grab("show-page-idle");
            }},
            {100, [t]() { t->eval("backend.refreshOpenShow(false)"); }},
            {700, [t, grab, state, showButton]() {
                state("single show");
                t->expect(t->eval("backend.status === 'Updating Long Wave Radio…'").toBool(), "single show: Updating Show…");
                t->expect(t->eval(showButton + QStringLiteral(".busy === true && ") + showButton
                                  + QStringLiteral(".icon.source.toString().indexOf('view-refresh-symbolic.svg') >= 0 && ") + showButton
                                  + QStringLiteral(".effectiveGlyph.toString() === theme.muted.toString() && ")
                                  + QStringLiteral("Math.abs(") + showButton + QStringLiteral(".width - Math.max(36 * theme.textScale, ")
                                  + showButton + QStringLiteral(".implicitWidth)) < 0.5 && Math.abs(") + showButton
                                  + QStringLiteral(".height - 36 * theme.textScale) < 0.5 && !") + showButton
                                  + QStringLiteral(".busyMarkItem.visible && !") + showButton
                                  + QStringLiteral(".tipItem.visible")).toBool(),
                          "show page: dimmed refresh glyph, fixed size, no Braille");
                grab("show-page-busy");
            }},
            {100, [t, showButton]() { t->click(t->centerOf(showButton), Qt::LeftButton); }},
            {350 + t->dwellMs, [t]() {
                t->expect(t->eval("backend.busy === true").toBool(),
                          "show page click is absorbed while refresh is running");
            }},
            {100, [t]() { t->eval("backend.stopRefresh()"); }},
            {350 + t->dwellMs, [t, grab, state]() {
                state("show page stopped");
                t->expect(t->eval("!backend.busy && backend.status === 'Stopped, 0 of 1 updated'").toBool(),
                          "stopRefresh() ended the show-page run");
                grab("show-page-stopped");
            }},
            {100, [ctl]() { ctl("/_nohold"); ctl("/_breakbad"); }},
            {300, [t]() {
                t->eval("win.back(); (function(){ for (var i = 0; i < shelfView.navCount; ++i) {"
                        " var it = shelfView.coverItemAt(i);"
                        " if (it && it.navTitle === 'Broken Antenna') { win.openShowPage(backend.shows.showIdAt(i)); return; } } })()");
            }},
            {700, [t]() { t->eval("backend.refreshOpenShow(false)"); }},
            {900 + t->dwellMs, [t, grab, state]() {
                state("single show failed");
                t->expect(t->eval("!backend.busy && statusPill.visible"
                                  " && backend.status === \"Couldn't refresh Broken Antenna — feed not found\"").toBool(),
                          "single show failure pill: Couldn't refresh Broken Antenna — feed not found");
                t->expect(t->eval("statusPill.jobError && statusPill.jobColor.toString() === theme.urgent.toString()").toBool(),
                          "single show failure pill is red");
                t->expect(!t->eval("backend.status").toString().contains(QStringLiteral("127.0.0.1")),
                          "single show failure pill has no technical error");
                grab("single-show-failed");
            }},
            {400, [state]() { state("end"); }},
        };
        t->runFrom(0);
        return;
    }
    const QString shot = qEnvironmentVariable("OMAEAR_UI_TEST_SHOT");
    if (!shot.isEmpty()) {
        t->steps = {
            {1500, [t]() { t->eval("helpOpen = true"); }},
            {800, [t, shot]() { t->expect(t->win->grabWindow().save(shot), "saved screenshot"); }},
        };
        t->run(0);
        return;
    }
    // OMAEAR_UI_TEST_PILL=<dir>: grab the status pill in busy, done and error
    // states (crop is the pill plus a little context). Theme files come from
    // the throwaway HOME; pair with OMAEAR_ROUNDING if needed.
    const QString pillShots = qEnvironmentVariable("OMAEAR_UI_TEST_PILL");
    if (!pillShots.isEmpty()) {
        QDir().mkpath(pillShots);
        auto grabPill = [t, pillShots](const char *state) {
            const QImage img = t->win->grabWindow();
            auto *item = qvariant_cast<QQuickItem *>(t->eval("statusPill"));
            t->expect(item && item->isVisible() && !img.isNull(), state);
            if (!item || img.isNull())
                return;
            const QPointF tl = item->mapToScene(QPointF(0, 0));
            const int pad = 36;
            const int x = qMax(0, int(std::floor(tl.x())) - pad);
            const int y = qMax(0, int(std::floor(tl.y())) - pad);
            const int w = qMin(img.width() - x, int(std::ceil(item->width())) + pad * 2);
            const int h = qMin(img.height() - y, int(std::ceil(item->height())) + pad * 2);
            const QString path = pillShots + QLatin1Char('/') + QLatin1String(state) + QStringLiteral(".png");
            t->expect(img.copy(x, y, w, h).save(path), state);
            img.save(pillShots + QLatin1Char('/') + QLatin1String(state) + QStringLiteral("-full.png"));
        };
        t->steps = {
            {800, [t]() {
                t->eval("backend.showStatus('Updating 3 of 12 podcasts', true)");
            }},
            {700, [grabPill]() { grabPill("busy"); }},
            {100, [t]() {
                t->eval("backend.showStatus('All podcasts updated.', false)");
            }},
            {200, [grabPill]() { grabPill("done"); }},
            {100, [t]() {
                t->eval("backend.showStatus('Updated 10 · 2 failed', false)");
            }},
            {200, [grabPill]() { grabPill("error"); }},
        };
        t->run(0);
        return;
    }
    // OMAEAR_UI_TEST_INSTANT=1 (or "full"/"cold"/"ticks1"): measurements.
    // Needs a library of at least 30 shows (seeded by the measure script).
    // Not part of the gate.
    const QString instantMode = qEnvironmentVariable("OMAEAR_UI_TEST_INSTANT");
    if (instantMode == QLatin1String("1") || instantMode == QLatin1String("full")
        || instantMode == QLatin1String("cold") || instantMode == QLatin1String("ticks1")
        || instantMode == QLatin1String("ticks15") || instantMode == QLatin1String("prewarm")
        || instantMode == QLatin1String("press") || instantMode == QLatin1String("sweep")
        || instantMode == QLatin1String("covers") || instantMode == QLatin1String("pages")) {
        auto readRollup = [](const char *key) -> long {
            std::ifstream in("/proc/self/smaps_rollup");
            std::string line;
            while (std::getline(in, line)) {
                if (line.rfind(key, 0) == 0) {
                    std::istringstream ss(line.substr(std::string(key).size()));
                    long kb = 0;
                    ss >> kb;
                    return kb;
                }
            }
            return -1;
        };
        auto logMem = [t, readRollup](int visited) {
            // Let hidden pages and the last decode settle.
            QCoreApplication::processEvents();
            const long rss = readRollup("Rss:");
            const long pss = readRollup("Pss:");
            const int warm = t->eval("win.warmShowCount").toInt();
            fprintf(stderr, "instant: mem after %d shows Rss=%ld kB Pss=%ld kB warm=%d\n",
                    visited, rss, pss, warm);
        };
        auto cpuMs = []() -> double {
            rusage ru{};
            getrusage(RUSAGE_SELF, &ru);
            return ru.ru_utime.tv_sec * 1000.0 + ru.ru_utime.tv_usec / 1000.0
                 + ru.ru_stime.tv_sec * 1000.0 + ru.ru_stime.tv_usec / 1000.0;
        };
        auto clickShown = [t](int index, const char *tag, int sample) {
            const QString js = QStringLiteral(
                "coverCache.markShowPress(); win.openShowPage(backend.shows.showIdAt(%1)); coverCache.armShowShown(win)")
                                    .arg(index);
            t->eval(js);
            QEventLoop loop;
            QObject::connect(t->win, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
            QTimer::singleShot(4000, &loop, &QEventLoop::quit);
            loop.exec();
            const double ms = t->eval("coverCache.lastClickToShownMs()").toDouble();
            fprintf(stderr, "instant: click-to-shown %s[%d] index=%d %.2f ms\n",
                    tag, sample, index, ms);
            return ms;
        };
        auto goShelf = [t]() {
            t->eval("while (win.pageKind !== 'shelf' && win.canGoBack) win.back()");
            QCoreApplication::processEvents();
        };
        auto median = [](QList<double> v) {
            std::sort(v.begin(), v.end());
            const int n = v.size();
            if (n == 0) return -1.0;
            if (n % 2) return v[n / 2];
            return 0.5 * (v[n / 2 - 1] + v[n / 2]);
        };
        auto worst = [](const QList<double> &v) {
            double m = -1;
            for (double x : v) if (x > m) m = x;
            return m;
        };
        auto summarize = [median, worst](const char *tag, const QList<double> &v) {
            fprintf(stderr, "instant: summary %s n=%d median=%.2f ms worst=%.2f ms\n",
                    tag, int(v.size()), median(v), worst(v));
        };

        t->steps = {
            {800, [t, goShelf, clickShown, logMem, summarize, median, worst, cpuMs, instantMode]() {
                t->expect(t->eval("pageKind").toString() == "shelf", "instant: starts on shelf");
                const int shows = t->eval("shelfView.navCount").toInt();
                t->expect(shows >= 30, "instant: library has at least 30 shows");
                if (shows < 30) return;
                t->eval("backend.setShelfView('gallery'); backend.setShelfColumns(4)");

                if (instantMode == QLatin1String("cold")) {
                    QList<double> cold;
                    for (int s = 0; s < 20; ++s) {
                        goShelf();
                        cold << clickShown(s, "cold", s);
                        goShelf();
                    }
                    summarize("cold", cold);
                    t->expect(true, "instant: cold measurements finished");
                    return;
                }
                if (instantMode == QLatin1String("prewarm") || instantMode == QLatin1String("press")) {
                    const bool hover = instantMode == QLatin1String("prewarm");
                    QList<double> samples;
                    for (int s = 0; s < 20; ++s) {
                        goShelf();
                        t->eval(QStringLiteral("win.prewarmShow(backend.shows.showIdAt(%1))").arg(s));
                        if (hover) {
                            // Same rest the hover timer uses, so decode can start.
                            QEventLoop wait;
                            QTimer::singleShot(t->eval("win.warmPrewarmMs").toInt(), &wait, &QEventLoop::quit);
                            wait.exec();
                        }
                        QCoreApplication::processEvents();
                        samples << clickShown(s, hover ? "prewarmed" : "press", s);
                        goShelf();
                    }
                    summarize(hover ? "prewarmed" : "press", samples);
                    t->expect(true, "instant: prewarm measurements finished");
                    return;
                }
                if (instantMode == QLatin1String("sweep")) {
                    // Hover-prewarm every tile in turn, no dwell. The cap must hold.
                    for (int i = 0; i < 30; ++i) {
                        t->eval(QStringLiteral("win.prewarmShow(backend.shows.showIdAt(%1))").arg(i));
                        QCoreApplication::processEvents();
                    }
                    logMem(0);
                    const int warm = t->eval("win.warmShowCount").toInt();
                    const int spec = t->eval("win.warmSpecCount").toInt();
                    fprintf(stderr, "instant: sweep warm=%d spec=%d cap=%d specCap=%d\n",
                            warm, spec, t->eval("win.warmShowCap").toInt(),
                            t->eval("win.warmSpecCap").toInt());
                    t->expect(spec <= 2 && warm <= 6, "instant: sweep keeps the spec cap and LRU cap");
                    t->expect(true, "instant: sweep finished");
                    return;
                }
                if (instantMode == QLatin1String("covers")) {
                    auto probe = [t](int index, const char *tag) {
                        const QString js = QStringLiteral(
                            "(function(){ var p = win.warmPageFor(backend.shows.showIdAt(%1));"
                            " if (!p) return 'no-page'; return p.coverProbe() })()")
                                             .arg(index);
                        const QString got = t->eval(js).toString();
                        fprintf(stderr, "instant: cover-probe %s index=%d %s\n",
                                tag, index, qPrintable(got));
                        return got;
                    };
                    // One real hover rest, to confirm the timer fires the same as prewarmShow().
                    goShelf();
                    t->eval("win.forgetAllWarm()");
                    t->hover(t->centerOf("shelfView.coverItemAt(0)"));
                    {
                        QEventLoop wait;
                        QTimer::singleShot(t->eval("win.warmPrewarmMs").toInt() + 50, &wait, &QEventLoop::quit);
                        wait.exec();
                    }
                    QCoreApplication::processEvents();
                    fprintf(stderr, "instant: hover-timer warmed=%s spec=%d\n",
                            t->eval("win.warmHas(backend.shows.showIdAt(0))").toBool() ? "yes" : "no",
                            t->eval("win.warmSpecCount").toInt());
                    probe(0, "after-hover");
                    t->eval("win.forgetAllWarm()");
                    goShelf();

                    QList<double> cold, prewarmed, reopened;
                    for (int s = 0; s < 10; ++s) {
                        goShelf();
                        t->eval("win.forgetAllWarm()");
                        QCoreApplication::processEvents();
                        cold << clickShown(s, "cold", s);
                        goShelf();
                    }
                    summarize("cold", cold);

                    for (int s = 10; s < 20; ++s) {
                        goShelf();
                        t->eval("win.forgetAllWarm()");
                        t->eval(QStringLiteral("win.prewarmShow(backend.shows.showIdAt(%1))").arg(s));
                        QEventLoop wait;
                        QTimer::singleShot(t->eval("win.warmPrewarmMs").toInt(), &wait, &QEventLoop::quit);
                        wait.exec();
                        QCoreApplication::processEvents();
                        if (s == 10)
                            probe(s, "after-prewarm");
                        prewarmed << clickShown(s, "prewarmed", s);
                        goShelf();
                    }
                    summarize("prewarmed", prewarmed);

                    for (int s = 20; s < 30; ++s) {
                        goShelf();
                        t->eval("win.forgetAllWarm()");
                        t->eval(QStringLiteral("win.openShowPage(backend.shows.showIdAt(%1))").arg(s));
                        QEventLoop wait;
                        QTimer::singleShot(200, &wait, &QEventLoop::quit);
                        wait.exec();
                        QCoreApplication::processEvents();
                        goShelf();
                        QCoreApplication::processEvents();
                        if (s == 20)
                            probe(s, "hidden-after-visit");
                        reopened << clickShown(s, "reopen", s);
                        goShelf();
                    }
                    summarize("reopen", reopened);
                    t->expect(true, "instant: covers measurements finished");
                    return;
                }
                if (instantMode == QLatin1String("ticks1") || instantMode == QLatin1String("ticks15")) {
                    const int pages = instantMode == QLatin1String("ticks15") ? 15 : 1;
                    // Raise the cap so a frozen 15-page set can be compared to main.
                    t->eval(QStringLiteral("if (win.warmShowCap !== undefined) win.warmShowCap = 30"));
                    for (int i = 0; i < pages; ++i) {
                        t->eval(QStringLiteral("win.openShowPage(backend.shows.showIdAt(%1))").arg(i));
                        QCoreApplication::processEvents();
                    }
                    goShelf();
                    const int warm = t->eval("win.warmShowCount").toInt();
                    const double t0 = cpuMs();
                    QElapsedTimer wall;
                    wall.start();
                    for (int n = 0; n < 8000; ++n)
                        t->eval("backend.playerStateChanged()");
                    QCoreApplication::processEvents();
                    fprintf(stderr, "instant: ticks %d-warm pages=%d warm=%d cpu=%.1f ms wall=%lld ms\n",
                            pages, pages, warm, cpuMs() - t0, qint64(wall.elapsed()));
                    t->expect(true, "instant: ticks measurements finished");
                    return;
                }

                if (instantMode == QLatin1String("pages")) {
                    auto timeSwitch = [t](const char *tag, const QString &js) {
                        QList<double> samples;
                        for (int s = 0; s < 10; ++s) {
                            t->eval(js);
                            QEventLoop loop;
                            QObject::connect(t->win, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
                            QTimer::singleShot(4000, &loop, &QEventLoop::quit);
                            loop.exec();
                            const double ms = t->eval("coverCache.lastPageSwitchMs()").toDouble();
                            samples << ms;
                            t->eval("if (win.pageKind !== 'shelf' && win.canGoBack) win.back()");
                            QCoreApplication::processEvents();
                        }
                        return samples;
                    };
                    // Warm up shows/queue once so steady-state page switching is measured cleanly.
                    t->eval("win.openShowPage(backend.shows.showIdAt(0)); win.back()");
                    QCoreApplication::processEvents();
                    t->eval("var ep = backend.episodesFor(backend.shows.showIdAt(0)).episodeIdAt(0); if (ep) backend.addToQueue(ep)");
                    QCoreApplication::processEvents();

                    summarize("shelf->show(warm)", timeSwitch("shelf->show", QStringLiteral("win.openShowPage(backend.shows.showIdAt(0))")));

                    t->eval("win.openShowPage(backend.shows.showIdAt(0))");
                    QCoreApplication::processEvents();
                    QList<double> showToEp, epToShow;
                    for (int s = 0; s < 10; ++s) {
                        t->eval("win.openEpisodePage(backend.episodesFor(backend.shows.showIdAt(0)).episodeIdAt(0))");
                        {
                            QEventLoop loop;
                            QObject::connect(t->win, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
                            QTimer::singleShot(4000, &loop, &QEventLoop::quit);
                            loop.exec();
                        }
                        showToEp << t->eval("coverCache.lastPageSwitchMs()").toDouble();
                        t->eval("win.back()");
                        {
                            QEventLoop loop;
                            QObject::connect(t->win, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
                            QTimer::singleShot(4000, &loop, &QEventLoop::quit);
                            loop.exec();
                        }
                        epToShow << t->eval("coverCache.lastPageSwitchMs()").toDouble();
                    }
                    summarize("show->episode", showToEp);
                    summarize("episode->show(back)", epToShow);
                    goShelf();

                    summarize("shelf->queue", timeSwitch("shelf->queue", QStringLiteral("win.openQueuePage()")));
                    summarize("shelf->search", timeSwitch("shelf->search", QStringLiteral("win.openSearchPage()")));
                    summarize("shelf->explore", timeSwitch("shelf->explore", QStringLiteral("win.openExplorePage()")));
                    t->expect(true, "instant: pages measurements finished");
                    return;
                }

                // RSS/Pss after visiting 1, 5, 15 and 30 shows (fresh process).
                for (int i = 0; i < 30; ++i) {
                    t->eval(QStringLiteral("win.openShowPage(backend.shows.showIdAt(%1))").arg(i));
                    QCoreApplication::processEvents();
                    goShelf();
                    if (i + 1 == 1 || i + 1 == 5 || i + 1 == 15 || i + 1 == 30)
                        logMem(i + 1);
                }

                // Warm reopen: the last 6 visited stay under the LRU cap (or all
                // of them on an uncapped baseline). Use the most recent index.
                QList<double> warm;
                const int warmIndex = 29;
                for (int s = 0; s < 20; ++s) {
                    goShelf();
                    warm << clickShown(warmIndex, "warm", s);
                    goShelf();
                }
                summarize("warm", warm);

                // Reopen after eviction: bump 6 other shows first so index 0
                // is evicted again before every sample (otherwise the first
                // reopen puts it back in the cap and the rest are warm).
                // On an uncapped baseline this stays a warm reopen.
                QList<double> evicted;
                const int cap = t->eval("win.warmShowCap").toInt();
                for (int s = 0; s < 20; ++s) {
                    goShelf();
                    if (cap > 0 && cap < 30) {
                        for (int i = 0; i < cap; ++i) {
                            t->eval(QStringLiteral("win.openShowPage(backend.shows.showIdAt(%1))").arg(24 + (i % 6)));
                            QCoreApplication::processEvents();
                        }
                        goShelf();
                    }
                    evicted << clickShown(0, "evicted", s);
                    goShelf();
                }
                summarize("evicted", evicted);

                // Cold first open of shows that have not been opened this run:
                // none remain after visiting 0..29. Report that and move on.
                // (The measure script runs a separate cold-only process.)

                // Simulated player ticks: fire playerStateChanged many times
                // with 1 vs 15 warm pages and compare process CPU.
                auto tickCpu = [t, goShelf, cpuMs](int pages, const char *tag) {
                    t->eval("win.warmShowCap"); // keep referenced
                    // Evict down by visiting only `pages` recent shows if the
                    // cap allows; otherwise just open `pages` shows.
                    goShelf();
                    // Drop extras by opening a unique set, then stay on shelf
                    // so hidden pages would still have been waking before the freeze.
                    for (int i = 0; i < pages; ++i) {
                        t->eval(QStringLiteral("win.openShowPage(backend.shows.showIdAt(%1))").arg(i));
                        QCoreApplication::processEvents();
                    }
                    goShelf();
                    const int warm = t->eval("win.warmShowCount").toInt();
                    const double t0 = cpuMs();
                    QElapsedTimer wall;
                    wall.start();
                    for (int n = 0; n < 8000; ++n)
                        t->eval("backend.playerStateChanged()");
                    QCoreApplication::processEvents();
                    const double cpu = cpuMs() - t0;
                    fprintf(stderr, "instant: ticks %s pages=%d warm=%d cpu=%.1f ms wall=%lld ms\n",
                            tag, pages, warm, cpu, qint64(wall.elapsed()));
                };
                // 15 first so we see the cost of a full set, then 1 (after
                // opening only show 0; extras may remain if there is no cap).
                tickCpu(15, "15-warm");

                t->expect(true, "instant: measurements finished");
            }},
        };
        t->run(0);
        return;
    }

    // OMAEAR_UI_TEST_BADGE_SHOTS=<dir>: crop the cover badges (counter + warning)
    // at rounding 0 and 8, gallery and list. Not part of the gate.
    const QString badgeShots = qEnvironmentVariable("OMAEAR_UI_TEST_BADGE_SHOTS");
    if (!badgeShots.isEmpty()) {
        QDir().mkpath(badgeShots);
        auto cropCover = [t, badgeShots](const char *name) {
            const QImage img = t->win->grabWindow();
            t->expect(img.save(badgeShots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral("-shelf.png")), name);
            const QString js = QStringLiteral(
                "(function(){ function find(it, name){ if (!it) return null;"
                " if (it.objectName === name) return it;"
                " for (var k = 0; k < it.children.length; ++k) {"
                "  var f = find(it.children[k], name); if (f) return f; } return null; }"
                " return find(shelfView.coverItemAt(0), 'coverBadges'); })()");
            auto *item = qvariant_cast<QQuickItem *>(t->eval(js));
            t->expect(item && item->isVisible(), "badge shot: cover badges visible");
            if (!item || !item->isVisible())
                return;
            const QPointF tl = item->mapToScene(QPointF(0, 0));
            const int pad = 8;
            const int x = qMax(0, int(tl.x()) - pad), y = qMax(0, int(tl.y()) - pad);
            const int w = qMin(img.width() - x, int(item->width()) + pad * 2);
            const int h = qMin(img.height() - y, int(item->height()) + pad * 2);
            QImage part = img.copy(x, y, w, h);
            part.save(badgeShots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral("-cover.png"));
            part.scaled(w * 4, h * 4, Qt::IgnoreAspectRatio, Qt::FastTransformation)
                .save(badgeShots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral("-cover-x4.png"));
        };
        t->steps = {
            {1500, [t]() {
                t->eval("backend.setShelfView('gallery'); backend.setShelfColumns(4)");
                t->eval("backend.setShowRefreshError(backend.shows.showIdAt(0), \"Couldn't refresh — feed not found\")");
                t->eval("theme.forceRounding(0)");
            }},
            {400, [t, cropCover]() {
                cropCover("gallery-r0");
                t->eval("theme.forceRounding(8)");
            }},
            {400, [t, cropCover]() {
                cropCover("gallery-r8");
                t->eval("backend.setShelfView('list')");
            }},
            {500, [t, cropCover]() {
                cropCover("list-r8");
                t->eval("theme.forceRounding(0)");
            }},
            {400, [t, cropCover]() {
                cropCover("list-r0");
                t->expect(true, "badge shots written");
            }},
        };
        t->run(0);
        return;
    }

    t->steps = {
        {1500, [t]() {
            t->expect(t->eval("pageKind").toString() == "shelf", "starts on shelf");
            // The copied library keeps the user's shelf view and column count.
            // Menu.popup() anchors its top-left at the cursor, so in list view
            // (and in a dense gallery) the center of cover 1 lies inside the
            // menu opened on cover 0. closePopupsAt only click-throughs a
            // press that misses the panel. Pin a wide gallery before any click.
            t->eval("backend.setShelfView('gallery'); backend.setShelfColumns(4)");
            t->expect(t->eval("shelfView.navCount >= 2").toBool(), "shelf shows at least 2 covers");
            t->eval("win.openShowPage(backend.shows.showIdAt(0))");
        }},
        {1300 + t->dwellMs, [t]() {
            t->expect(t->eval("pageKind").toString() == "show", "show page opened");
            // Right-click an episode row (its description area: left part of the row).
            t->click(t->centerOf("activeShow().rowItemAt(0)"), Qt::RightButton);
        }},
        {900 + t->dwellMs, [t]() {
            t->expect(t->eval("activeShow().episodeMenuOpen").toBool(), "episode menu open after right-click");
            t->click(t->centerOf("activeShow().backItem"), Qt::LeftButton);
        }},
        {1000 + t->dwellMs, [t]() {
            t->expect(t->eval("pageKind").toString() == "shelf", "one click on Back closes menu AND goes back");
            t->eval("backend.setShelfView('gallery'); backend.setShelfColumns(4)");
            t->eval("backend.setShowRefreshError(backend.shows.showIdAt(0), \"Couldn't refresh — feed not found\")");
            t->eval("theme.forceRounding(0)");
        }},
        {250, [t]() {
            const QString js = QStringLiteral(
                "(function(){ function find(it, name){ if (!it) return null;"
                " if (it.objectName === name) return it;"
                " for (var k = 0; k < it.children.length; ++k) {"
                "  var f = find(it.children[k], name); if (f) return f; } return null; }"
                " var cover = shelfView.coverItemAt(0);"
                " var c = find(cover, 'unheardBadge'); var w = find(cover, 'refreshWarning');"
                " if (!c || !w || !c.visible || !w.visible) return 'missing';"
                " if (theme.rounding !== 0) return 'rounding';"
                " if (c.radius !== 0 || w.radius !== 0) return 'radius ' + c.radius + ',' + w.radius;"
                " if (Math.abs((w.x + w.width + 4) - c.x) > 0.5) return 'gap';"
                " if (Math.abs(w.y - c.y) > 0.5) return 'y';"
                " return 'ok'; })()");
            t->expect(t->eval(js).toString() == "ok",
                      "cover badges (gallery, rounding 0): square, warning just left of the counter");
            t->eval("theme.forceRounding(8)");
        }},
        {250, [t]() {
            const QString js = QStringLiteral(
                "(function(){ function find(it, name){ if (!it) return null;"
                " if (it.objectName === name) return it;"
                " for (var k = 0; k < it.children.length; ++k) {"
                "  var f = find(it.children[k], name); if (f) return f; } return null; }"
                " var cover = shelfView.coverItemAt(0);"
                " var c = find(cover, 'unheardBadge'); var w = find(cover, 'refreshWarning');"
                " if (!c || !w || !c.visible || !w.visible) return 'missing';"
                " var expect = theme.rounding > 0 ? theme.rButton : 0;"
                " var wExpect = theme.rounding > 0"
                "  ? Math.min(Math.round(theme.rButton * (w.size / (22 * theme.textScale))), Math.round(w.size / 2)) : 0;"
                " if (c.radius !== expect || w.radius !== wExpect) return 'radius ' + c.radius + ',' + w.radius;"
                " if (Math.abs((w.x + w.width + 4) - c.x) > 0.5) return 'gap';"
                " if (Math.abs(w.y - c.y) > 0.5) return 'y';"
                " return 'ok'; })()");
            t->expect(t->eval(js).toString() == "ok",
                      "cover badges (gallery, rounding 8): counter radius, warning just left of it");
            t->eval("backend.setShelfView('list')");
        }},
        {400, [t]() {
            const QString js = QStringLiteral(
                "(function(){ function find(it, name){ if (!it) return null;"
                " if (it.objectName === name) return it;"
                " for (var k = 0; k < it.children.length; ++k) {"
                "  var f = find(it.children[k], name); if (f) return f; } return null; }"
                " var cover = shelfView.coverItemAt(0);"
                " var c = find(cover, 'unheardBadge'); var w = find(cover, 'refreshWarning');"
                " if (!c || !w || !c.visible || !w.visible) return 'missing';"
                " var expect = theme.rounding > 0 ? theme.rButton : 0;"
                " var wExpect = theme.rounding > 0"
                "  ? Math.min(Math.round(theme.rButton * (w.size / (22 * theme.textScale))), Math.round(w.size / 2)) : 0;"
                " if (c.radius !== expect || w.radius !== wExpect) return 'radius ' + c.radius + ',' + w.radius;"
                " if (Math.abs((w.x + w.width + 4) - c.x) > 0.5) return 'gap';"
                " if (Math.abs(w.y - c.y) > 0.5) return 'y';"
                " return 'ok'; })()");
            t->expect(t->eval(js).toString() == "ok",
                      "cover badges (list, rounding 8): counter radius, warning just left of it");
            t->eval("theme.forceRounding(0)");
        }},
        {250, [t]() {
            const QString js = QStringLiteral(
                "(function(){ function find(it, name){ if (!it) return null;"
                " if (it.objectName === name) return it;"
                " for (var k = 0; k < it.children.length; ++k) {"
                "  var f = find(it.children[k], name); if (f) return f; } return null; }"
                " var cover = shelfView.coverItemAt(0);"
                " var c = find(cover, 'unheardBadge'); var w = find(cover, 'refreshWarning');"
                " if (!c || !w || !c.visible || !w.visible) return 'missing';"
                " if (c.radius !== 0 || w.radius !== 0) return 'radius ' + c.radius + ',' + w.radius;"
                " if (Math.abs((w.x + w.width + 4) - c.x) > 0.5) return 'gap';"
                " if (Math.abs(w.y - c.y) > 0.5) return 'y';"
                " return 'ok'; })()");
            t->expect(t->eval(js).toString() == "ok",
                      "cover badges (list, rounding 0): square, warning just left of the counter");
            t->eval("backend.setShowRefreshError(backend.shows.showIdAt(0), '')");
            t->eval("backend.setShelfView('gallery'); backend.setShelfColumns(4)");
            t->eval("theme.forceRounding(0)");
            t->click(t->centerOf("shelfView.coverItemAt(0)"), Qt::RightButton);
        }},
        {900 + t->dwellMs, [t]() {
            t->expect(t->eval("shelfView.coverMenuOpen").toBool()
                      && t->eval("shelfView.coverMenuShow").toDouble() == t->eval("backend.shows.showIdAt(0)").toDouble(),
                      "cover menu open on cover 0");
            const QPointF cover1 = t->centerOf("shelfView.coverItemAt(1)");
            const bool outside = !t->eval(QStringLiteral("shelfView.coverMenuContains(%1, %2)")
                                               .arg(cover1.x(), 0, 'f', 1)
                                               .arg(cover1.y(), 0, 'f', 1)).toBool();
            fprintf(stderr, "[uitest] cover 1 center %.1f,%.1f is %s the open menu\n",
                    cover1.x(), cover1.y(), outside ? "outside" : "INSIDE");
            t->expect(outside, "cover 1 center is outside the menu opened for cover 0");
            // Omarchy 4.5 menu card: 4px padding, 28px rows, at least 150px wide, a disabled row at 45%.
            t->expect(t->eval("shelfView.coverMenuObject.padding === 4 && shelfView.coverMenuObject.width >= 150").toBool(),
                      "menu card: 4px padding, at least 150px wide");
            t->expect(t->eval("(function(){ var m = shelfView.coverMenuObject, n = 0;"
                              " for (var i = 0; i < m.count; ++i) { var e = m.itemAt(i);"
                              "   if (e.text === undefined || !e.visible) continue; ++n;"
                              "   if (e.height !== Math.round(28 * theme.textScale)) return false;"
                              "   if (e.leftPadding !== 10) return false; }"
                              " return n >= 5 })()").toBool(), "menu rows are 28px with 10px left padding");
            t->expect(t->eval("(function(){ var m = shelfView.coverMenuObject;"
                              " for (var i = 0; i < m.count; ++i) { var e = m.itemAt(i);"
                              "   if (e.text === undefined || !e.visible) continue;"
                              "   if (e.enabled !== (e.contentItem.opacity === 1.0)) return false;"
                              "   if (!e.enabled && e.contentItem.opacity !== 0.45) return false; }"
                              " return true })()").toBool(), "menu: disabled rows are at 45% opacity, enabled rows at full");
            t->expect(t->eval("(function(){ var m = shelfView.coverMenuObject; var sep = 0;"
                              " for (var i = 0; i < m.count; ++i) { var e = m.itemAt(i);"
                              "   if (e.text === undefined && e.visible) { if (e.height !== 11) return false; ++sep; } }"
                              " return sep >= 2 })()").toBool(), "menu separators are 11px slots");
            t->click(cover1, Qt::RightButton);
        }},
        {1000 + t->dwellMs, [t]() {
            t->expect(t->eval("shelfView.coverMenuOpen").toBool()
                      && t->eval("shelfView.coverMenuShow").toDouble() == t->eval("backend.shows.showIdAt(1)").toDouble(),
                      "right-click on cover 1 reopens the menu for cover 1");
            // Somewhere on the shelf, clear of the 4.5-sized menu (about 200x210 at cover 1).
            t->click(QPointF(700, 700), Qt::LeftButton);
        }},
        {900 + t->dwellMs, [t]() {
            t->expect(!t->eval("shelfView.coverMenuOpen").toBool(), "left-click elsewhere closes the menu");
            // Keyboard: the menu key opens it with the first usable row lit; Down moves the
            // cursor; Escape closes it.
            t->eval("shelfView.kbdIndex = 0; shelfView.openNavMenu()");
        }},
        {600, [t]() {
            t->expect(t->eval("shelfView.coverMenuOpen && shelfView.coverMenuObject.currentIndex >= 0").toBool(),
                      "menu opened from the keyboard has a cursor row");
            const int first = t->eval("shelfView.coverMenuObject.currentIndex").toInt();
            t->expect(t->eval("(function(){ var e = shelfView.coverMenuObject.itemAt(shelfView.coverMenuObject.currentIndex);"
                              " return e.highlighted && e.cursor && e.contentItem.color.toString() === theme.accent.toString() })()").toBool(),
                      "keyboard cursor row: accent text");
            // Moving the cursor (what Down does in the open menu; the offscreen window keeps
            // key focus on a hidden item here, so the move is made on the menu itself).
            t->eval("shelfView.coverMenuObject.currentIndex = shelfView.coverMenuObject.currentIndex + 1");
            t->expect(t->eval(QStringLiteral("(function(){ var m = shelfView.coverMenuObject; var a = m.itemAt(%1), b = m.itemAt(m.currentIndex);"
                                             " return m.currentIndex > %1 && b.cursor && b.contentItem.color.toString() === theme.accent.toString()"
                                             " && !a.cursor && a.contentItem.color.toString() === theme.foreground.toString() })()").arg(first)).toBool(),
                      "moving the menu cursor lights the next row in accent and releases the old one");
            t->key(Qt::Key_Escape);
        }},
        {600, [t]() {
            t->expect(!t->eval("shelfView.coverMenuOpen").toBool(), "Escape closes the menu");
            // Dialogs (Omarchy 4.5 ConfirmDialog): keys and default selection.
            t->eval("win.confirmUnsubscribe(backend.shows.showIdAt(0), 'Alpha Show')");
        }},
        {500, [t]() {
            // Single Unsubscribe starts on the confirm button (Allan's decision), urgent colour.
            t->expect(t->eval("confirmRemove && dialog.visible && dialog.selectedIndex === 1 && !dialog.startOnCancel").toBool(),
                      "start: Unsubscribe (one podcast) starts on Unsubscribe");
            t->expect(t->eval("dialog.message === 'Unsubscribe from Alpha Show?' && dialog.actionLabel === 'Unsubscribe'").toBool(),
                      "Unsubscribe dialog: question names the show, button carries the verb");
            t->expect(t->eval("dialog.actionTone.toString() === theme.urgent.toString()").toBool(), "destructive confirm uses the urgent colour");
            t->expect(t->eval("dialog.width <= 370 && dialog.border.width === 1 && dialog.radius === theme.rounding").toBool(),
                      "dialog card: at most 370 wide, 1px border, live corner radius");
            t->expect(t->eval("dialog.cancelButton.width >= 88 && dialog.cancelButton.height === Math.round(34 * theme.textScale)"
                              " && dialog.actionButton.width >= 88 && dialog.cancelButton.radius === 0").toBool(),
                      "dialog buttons: at least 88x34, square");
            t->expect(t->eval("dialog.cancelButton.mapToItem(dialog, 0, 0).x < dialog.actionButton.mapToItem(dialog, 0, 0).x"
                              " && Math.abs(dialog.actionButton.mapToItem(dialog, dialog.actionButton.width, 0).x - (dialog.width - 18)) < 1").toBool(),
                      "dialog buttons: Cancel left, action rightmost at the 18px padding");
            t->key(Qt::Key_Left);
            t->expect(t->eval("dialog.selectedIndex === 0").toBool(), "dialog: Left swaps the selection to Cancel");
            t->key(Qt::Key_Right);
            t->expect(t->eval("dialog.selectedIndex === 1").toBool(), "dialog: Right swaps it back");
            t->key(Qt::Key_Tab);
            t->expect(t->eval("dialog.selectedIndex === 0").toBool(), "dialog: Tab swaps");
            t->key(Qt::Key_Backtab);
            t->expect(t->eval("dialog.selectedIndex === 1").toBool(), "dialog: Shift+Tab swaps");
            t->key(Qt::Key_H, QStringLiteral("h"));
            t->expect(t->eval("dialog.selectedIndex === 0").toBool(), "dialog: h swaps");
            t->key(Qt::Key_L, QStringLiteral("l"));
            t->expect(t->eval("dialog.selectedIndex === 1").toBool(), "dialog: l swaps");
            t->key(Qt::Key_H, QStringLiteral("h"));
            t->key(Qt::Key_Return);   // Enter on Cancel: closes, removes nothing
        }},
        {500, [t]() {
            t->expect(t->eval("!confirmRemove && !dialog.visible && backend.showCount >= 2").toBool(), "dialog: Enter on Cancel closes it and removes nothing");
            t->eval("win.confirmUnsubscribeAll()");
        }},
        {500, [t]() {
            t->expect(t->eval("confirmUnsubAll && dialog.selectedIndex === 1 && !dialog.startOnCancel").toBool(), "start: Unsubscribe from all step 1 starts on the confirm button");
            t->expect(t->eval("dialog.destructive && dialog.actionTone.toString() === theme.urgent.toString()").toBool(), "Unsubscribe from all step 1 confirm uses the urgent colour");
            t->eval("dialog.accepted()");   // Enter would only move to step 2
        }},
        {500, [t]() {
            t->expect(t->eval("confirmUnsubAll2 && dialog.selectedIndex === 0 && dialog.destructive").toBool(),
                      "start: Unsubscribe from all step 2 starts on Cancel, urgent confirm");
            t->key(Qt::Key_Escape);
        }},
        {400, [t]() {
            t->expect(t->eval("!confirmUnsubAll2 && !dialog.visible && backend.showCount >= 2").toBool(), "dialog: Escape cancels");
            t->eval("win.confirmMarkShow(backend.shows.showIdAt(0), 'Alpha Show')");
        }},
        {500, [t]() {
            t->expect(t->eval("confirmAll && dialog.selectedIndex === 0 && dialog.startOnCancel").toBool(), "start: Mark all as played starts on Cancel");
            t->expect(t->eval("dialog.destructive && dialog.actionTone.toString() === theme.urgent.toString()").toBool(), "Mark all as played confirm uses the urgent colour");
            t->key(Qt::Key_Escape);
        }},
        {400, [t]() {
            t->expect(t->eval("!confirmAll").toBool(), "dialog: Escape cancels (Mark all as played)");
            t->eval("win.confirmMarkShow(backend.shows.showIdAt(0), 'Alpha Show')");
        }},
        {400, [t]() {
            t->expect(t->eval("confirmAll && dialog.selectedIndex === 0").toBool(),
                      "dialog: Mark all opens on Cancel before Space check");
            t->key(Qt::Key_Space);
        }},
        {400, [t]() {
            t->expect(t->eval("!confirmAll").toBool(),
                      "dialog: Space activates the selected button instead of playback");
            t->expect(t->eval("searchPage.fieldPlaceholder === ''").toBool(),
                      "search: no duplicate Material placeholderText");
            t->eval("win.confirmQueue = true");
        }},
        {500, [t]() {
            t->expect(t->eval("confirmQueue && dialog.selectedIndex === 1 && !dialog.startOnCancel && dialog.destructive").toBool(),
                      "start: Clear queue keeps the 4.5 default, on the confirm button");
            t->key(Qt::Key_Escape);
        }},
        {400, [t]() {
            t->expect(t->eval("!confirmQueue").toBool(), "dialog: Escape cancels (Clear queue)");
            t->eval("feedField.text = ''; win.addOpen = true");
        }},
        {500, [t]() {
            t->expect(t->eval("addOpen && dialog.selectedIndex === 1 && !dialog.startOnCancel && feedField.activeFocus").toBool(),
                      "start: Add feed focuses the field, confirm selected");
            t->expect(t->eval("!dialog.destructive && dialog.actionTone.toString() === theme.accent.toString()").toBool(), "non-destructive confirm (Add) uses the accent");
            t->eval("win.closeModals(); win.confirmUnsubscribe(backend.shows.showIdAt(0), 'Alpha Show')");
        }},
        {500, [t]() {
            // A click on the scrim (outside the card) cancels.
            t->click(QPointF(40, 600), Qt::LeftButton);
        }},
        {500 + t->dwellMs, [t]() {
            t->expect(t->eval("!confirmRemove").toBool(), "dialog: a click on the scrim cancels");
        }},
        // Live theme: the app watches the theme files, so rewriting them under the throwaway HOME
        // must recolour the open window (this is how an Omarchy theme switch reaches it).
        {200, [t]() {
            themeWrite(QStringLiteral("colors.toml"), QStringLiteral("mode = \"dark\"\naccent = \"#ff5500\"\nbackground = \"#112233\"\nforeground = \"#ddeeff\"\nred = \"#aa0000\"\n"));
        }},
        {900, [t]() {
            t->expect(t->eval("theme.background.toString() === '#112233' && theme.foreground.toString() === '#ddeeff' && theme.accent.toString() === '#ff5500'").toBool(),
                      "theme: a new colors.toml (first one, dirs created) recolours the app");
            t->expect(t->eval("theme.popupBackground.toString() === '#112233' && theme.popupText.toString() === '#ddeeff' && theme.border.toString() === '#ff5500'").toBool(),
                      "theme: popups follow background and foreground, the border falls back to the accent");
            themeWrite(QStringLiteral("colors.toml"), QStringLiteral("mode = \"light\"\naccent = \"#1e66f5\"\nbackground = \"#eff1f5\"\nforeground = \"#4c4f69\"\nred = \"#d20f39\"\n"));
        }},
        {900, [t]() {
            t->expect(t->eval("theme.background.toString() === '#eff1f5' && theme.foreground.toString() === '#4c4f69' && !theme.darkMode").toBool(),
                      "theme: rewriting colors.toml in place switches dark to light");
            // Omarchy writes the generated shell.toml next to it: popups.border = hyprland.active-border.
            themeWrite(QStringLiteral("shell.toml"), QStringLiteral("[hyprland]\nactive-border = \"rgba(33ccffee) rgba(00ff99ee) 45deg\"\n[popups]\nbackground = \"#eff1f5\"\ntext = \"#4c4f69\"\nborder = \"hyprland.active-border\"\nborder-alpha = 1.0\n"));
        }},
        {900, [t]() {
            t->expect(t->eval("theme.border.toString() === '#33ccff'").toBool(), "theme: popups.border resolves hyprland.active-border to its first stop");
            // A whole-directory swap, like a theme switch replacing current/theme.
            themeSwapDir(QStringLiteral("colors.toml"), QStringLiteral("mode = \"dark\"\naccent = \"#7aa2f7\"\nbackground = \"#1a1b26\"\nforeground = \"#a9b1d6\"\nred = \"#f7768e\"\n"),
                         QStringLiteral("shell.toml"), QStringLiteral("[popups]\nborder = \"accent\"\n"));
        }},
        {1200, [t]() {
            t->expect(t->eval("theme.background.toString() === '#1a1b26' && theme.darkMode && theme.border.toString() === '#7aa2f7'").toBool(),
                      "theme: swapping the whole theme directory recolours the app (border = accent role)");
            // A user override in ~/.config/omarchy/shell.toml wins; it is picked up with the next change.
            userShellWrite(QStringLiteral("[popups]\nborder = \"#123456\"\nborder-alpha = 0.5\n"));
            themeWrite(QStringLiteral("colors.toml"), QStringLiteral("mode = \"dark\"\naccent = \"#7aa2f7\"\nbackground = \"#1a1b26\"\nforeground = \"#a9b1d6\"\nred = \"#f7768e\"\n"));
        }},
        {900, [t]() {
            t->expect(t->eval("theme.border.toString() === '#80123456' || theme.border.toString() === '#123456'").toBool()
                      && qAbs(t->eval("theme.border.a").toDouble() - 0.5) < 0.01, "theme: user shell.toml overrides the border and its alpha");
            // The open menu really draws with the live theme colours.
            t->eval("shelfView.openEmptyMenu()");
        }},
        {500, [t]() {
            t->expect(t->eval("(function(){ var m = shelfView.coverMenuObject;"
                              " return m.background.color.toString() === theme.popupBackground.toString()"
                              " && m.background.border.color.toString() === theme.border.toString()"
                              " && m.background.radius === theme.rounding })()").toBool(),
                      "menu card follows the live theme (background, border, radius)");
            t->expect(t->eval("(function(){ var m = shelfView.coverMenuObject; var e = m.itemAt(m.count - 1);"
                              " for (var i = 0; i < m.count; ++i) { e = m.itemAt(i); if (e.text !== undefined && e.enabled && e.visible && !e.cursor) break }"
                              " return e.contentItem.color.toString() === theme.popupText.toString() })()").toBool(),
                      "menu row text follows the live theme");
            t->eval("win.openPopup && win.openPopup.close()");
            // Drop the user shell.toml from the previous step so the new theme's
            // own colours (including the border) are what we assert.
            QFile::remove(QDir::homePath() + QStringLiteral("/.config/omarchy/shell.toml"));
            // Omarchy swap: stage next-theme first so the watcher can fire while
            // the old theme is still current, then rm+mv like omarchy-theme-set.
            // Three concurrent Omarchy swaps. An unfixed watcher often lands on
            // the previous theme or the defaults after a mid-swap load; any one
            // miss fails the test. The debounce fix must follow every swap.
            themeOmarchySwapInBackground(
                QStringLiteral("mode = \"light\"\naccent = \"#d7263d\"\nbackground = \"#f4f1de\"\nforeground = \"#2b2d42\"\nred = \"#c1121f\"\n"),
                QStringLiteral("[hyprland]\nactive-border = \"#3d5a80\"\n[popups]\nbackground = \"#f4f1de\"\ntext = \"#2b2d42\"\nborder = \"hyprland.active-border\"\nborder-alpha = 1.0\n"),
                50);
        }},
        {800, [t]() {
            const QString got = t->eval("theme.background.toString() + ' ' + theme.foreground.toString() + ' ' + theme.accent.toString() + ' dark=' + theme.darkMode + ' border=' + theme.border.toString()").toString();
            qWarning().noquote() << "[uitest] omarchy-swap 1 colours:" << got;
            t->expect(got == QStringLiteral("#f4f1de #2b2d42 #d7263d dark=false border=#3d5a80"),
                      "theme: after an Omarchy-style directory swap, the app has the new colours");
            themeOmarchySwapInBackground(
                QStringLiteral("mode = \"dark\"\naccent = \"#7c5cbf\"\nbackground = \"#1b1424\"\nforeground = \"#e6d5f2\"\nred = \"#e85d75\"\n"),
                QStringLiteral("[hyprland]\nactive-border = \"#9b72cf\"\n[popups]\nbackground = \"#1b1424\"\ntext = \"#e6d5f2\"\nborder = \"hyprland.active-border\"\nborder-alpha = 1.0\n"),
                50);
        }},
        {800, [t]() {
            const QString got = t->eval("theme.background.toString() + ' ' + theme.foreground.toString() + ' ' + theme.accent.toString() + ' dark=' + theme.darkMode + ' border=' + theme.border.toString()").toString();
            qWarning().noquote() << "[uitest] omarchy-swap 2 colours:" << got;
            t->expect(got == QStringLiteral("#1b1424 #e6d5f2 #7c5cbf dark=true border=#9b72cf"),
                      "theme: a second Omarchy-style swap follows to the newest colours");
            themeOmarchySwapInBackground(
                QStringLiteral("mode = \"light\"\naccent = \"#0b6e4f\"\nbackground = \"#f0efe9\"\nforeground = \"#1c1c1a\"\nred = \"#a4161a\"\n"),
                QStringLiteral("[hyprland]\nactive-border = \"#2a9d8f\"\n[popups]\nbackground = \"#f0efe9\"\ntext = \"#1c1c1a\"\nborder = \"hyprland.active-border\"\nborder-alpha = 1.0\n"),
                50);
        }},
        {800, [t]() {
            const QString got = t->eval("theme.background.toString() + ' ' + theme.foreground.toString() + ' ' + theme.accent.toString() + ' dark=' + theme.darkMode + ' border=' + theme.border.toString()").toString();
            qWarning().noquote() << "[uitest] omarchy-swap 3 colours:" << got;
            t->expect(got == QStringLiteral("#f0efe9 #1c1c1a #0b6e4f dark=false border=#2a9d8f"),
                      "theme: a third Omarchy-style swap follows to the newest colours");
            // Theme files gone: back to the defaults, border = accent.
            themeRemove();
        }},
        {900, [t]() {
            t->expect(t->eval("theme.border.toString() === theme.accent.toString() && theme.popupBackground.toString() === theme.background.toString()").toBool(),
                      "theme: with the files gone, the popup border is the accent again");
            t->expect(t->eval("theme.green.toString() === '#98c379'").toBool(),
                      "theme: with the files gone, green falls back to the dark default");
            t->eval("win.closeModals(); while (win.pageKind !== 'shelf' && win.canGoBack) win.back()");
            themeWrite(QStringLiteral("colors.toml"),
                       QStringLiteral("mode = \"dark\"\naccent = \"#77baf3\"\nbackground = \"#193e58\"\n"
                                      "foreground = \"#eee2cc\"\ngreen = \"#a9c972\"\nurgent = \"#ff8e7c\"\n"));
            themeWrite(QStringLiteral("shell.toml"),
                       QStringLiteral("[hyprland]\nactive-border = \"#6ba7d8\"\n[popups]\n"
                                      "background = \"#193e58\"\nbackground-alpha = 0.95\n"
                                      "text = \"#eee2cc\"\nborder = \"hyprland.active-border\"\nborder-alpha = 1.0\n"));
        }},
        {900, [t]() {
            t->expect(t->eval("theme.accent.toString() === '#77baf3' && theme.green.toString() === '#a9c972' && theme.urgent.toString() === '#ff8e7c'").toBool(),
                      "status pill: job colour slots follow the theme");
            t->eval("theme.forceRounding(0)");
            t->eval("backend.showStatus('Updating 3 of 12 podcasts', true)");
        }},
        {700, [t]() {
            t->expect(t->eval("statusPill.visible && statusPill.jobBusy && !statusPill.jobError"
                              " && statusPill.jobColor.toString() === theme.accent.toString()").toBool(),
                      "status pill: busy uses the accent");
            t->expect(t->eval("statusPill.color.toString() === theme.popupBackground.toString()"
                              " && Math.abs(statusPill.color.a - 0.95) < 0.01").toBool(),
                      "status pill: background is the popup colour at its alpha");
            t->expect(t->eval("statusPill.border.width === 1 && statusPill.border.color.toString() === theme.border.toString()").toBool(),
                      "status pill: busy border is the popup border, 1px");
            t->expect(t->eval("statusPill.radius === 0 && statusBadge.radius === 0 && theme.rounding === 0").toBool(),
                      "status pill: rounding 0 keeps a square pill and a square badge");
            t->expect(t->eval("Math.abs(statusBadge.color.a - 0.18) < 0.01"
                              " && Math.abs(statusBadge.color.r - statusPill.jobColor.r) < 0.01"
                              " && Math.abs(statusBadge.color.g - statusPill.jobColor.g) < 0.01"
                              " && Math.abs(statusBadge.color.b - statusPill.jobColor.b) < 0.01").toBool(),
                      "status pill: badge fill is the job colour at 18%");
            t->expect(t->eval("globalStatus.color.toString() === theme.popupText.toString()"
                              " && globalStatus.font.pixelSize === theme.heading"
                              " && globalStatus.font.weight === Font.Bold").toBool(),
                      "status pill: text is the popup foreground, bold, at heading size");
            t->expect(t->eval("!statusPill.enabled && !statusPill.activeFocus && !globalStatus.activeFocus"
                              " && !globalStatus.activeFocusOnPress").toBool(),
                      "status pill: not enabled and not focused");
            t->eval("theme.forceRounding(8)");
            t->eval("backend.showStatus('All podcasts updated.', false)");
        }},
        {200, [t]() {
            t->expect(t->eval("!statusPill.jobBusy && !statusPill.jobError"
                              " && statusPill.jobColor.toString() === theme.green.toString()").toBool(),
                      "status pill: done uses the theme's green slot");
            t->expect(t->eval("statusPill.border.color.toString() === theme.border.toString()").toBool(),
                      "status pill: done keeps the popup border");
            t->expect(t->eval("statusPill.radius === 8 && statusBadge.radius === Math.round(statusPill.badgeSize / 2)"
                              " && statusPill.iconLift === 0").toBool(),
                      "status pill: rounding above 0 makes a rounded pill and a circle badge");
            t->eval("backend.showStatus('Updated 10 · 2 failed', false)");
        }},
        {200, [t]() {
            t->expect(t->eval("statusPill.jobError && statusPill.jobColor.toString() === theme.urgent.toString()").toBool(),
                      "status pill: error uses the urgent colour");
            t->expect(t->eval("statusPill.border.color.toString() === theme.urgent.toString()"
                              " && globalStatus.color.toString() === theme.popupText.toString()").toBool(),
                      "status pill: error border takes urgent, text stays the popup foreground");
            t->expect(t->eval("statusPill.iconLift > 0 && statusBadge.radius === Math.round(statusPill.badgeSize / 2)").toBool(),
                      "status pill: the warning icon lifts only in a circle badge");
            t->eval("theme.forceRounding(0)");
        }},
        {200, [t]() {
            t->expect(t->eval("statusPill.radius === 0 && statusBadge.radius === 0 && statusPill.iconLift === 0").toBool(),
                      "status pill: rounding 0 makes the badge square and does not lift the warning");
            t->expect(t->eval("statusPill.isErrorStatus('2 feeds couldn\\'t update')"
                              " && statusPill.isErrorStatus('Updated 46 · 2 failed')"
                              " && statusPill.isErrorStatus('Stopped, 6 of 9 updated · 1 failed')"
                              " && !statusPill.isErrorStatus('Updating 30 of 48 podcasts · 2 failed')"
                              " && !statusPill.isErrorStatus('All podcasts updated.')"
                              " && !statusPill.isErrorStatus('Added to queue.')").toBool(),
                      "status pill: error wording is recognised, success is not");
            t->click(t->centerOf("statusPill"), Qt::LeftButton);
        }},
        {400, [t]() {
            t->expect(t->eval("!statusPill.activeFocus && !globalStatus.activeFocus && !statusPill.enabled").toBool(),
                      "status pill: a click does not focus it");
            t->eval("backend.showStatus('', false)");
            t->eval("theme.forceRounding(0)");
            themeRemove();
            t->eval("win.openShowPage(backend.shows.showIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'show' && win.warmHas(backend.shows.showIdAt(0))").toBool(),
                      "warm page created for the open show");
            t->frozenAt = t->eval("win.warmPageFor(backend.shows.showIdAt(0)).backendNotifyCount").toInt();
            t->eval("win.openShowPage(backend.shows.showIdAt(1))");
        }},
        {200, [t]() {
            t->eval("backend.openShowChanged()");
            const int now = t->eval("win.warmPageFor(backend.shows.showIdAt(0)).backendNotifyCount").toInt();
            t->expect(now == t->frozenAt && t->frozenAt >= 0,
                      "hidden show page is frozen (no backend notifies)");
            t->expect(t->eval("win.warmPageFor(backend.shows.showIdAt(1)) !== null").toBool(),
                      "visible show page is still warm");
            t->eval("(function(){ for (var i = 0; i < 8; ++i) win.rememberShow(1000 + i) })()");
            t->expect(t->eval("win.warmShowCount === win.warmShowCap && win.warmShowCap === 6").toBool(),
                      "warm pages are capped at 6");
            t->expect(t->eval("win.warmHas(backend.openShowId)").toBool(),
                      "the visible show is not evicted");
            t->expect(t->eval("!win.warmHas(1000) && win.warmHas(1007)").toBool(),
                      "the oldest hidden page is evicted first");
            t->expect(t->eval("win.oldestEvictableId([1, 2, 3], 3, 1) === 2 && win.oldestEvictableId([1, 3], 3, 1) === 0").toBool(),
                      "the playing show is not evicted when another page is visible");
            t->expect(t->eval("win.oldestEvictableId([1, 2, 3], 3, 0, [2]) === 1").toBool(),
                      "a lone speculative page is kept if an opened hidden page can go");
            t->expect(t->eval("win.oldestEvictableId([1, 2, 3], 3, 0, [1, 2]) === 1").toBool(),
                      "an older speculative page is evicted before the newest one");
            t->eval("while (win.pageKind !== 'shelf' && win.canGoBack) win.back(); win.forgetAllWarm()");
        }},
        {200, [t]() {
            auto coverProbe = [t]() -> QString {
                return t->eval(
                    "(function(){ var p = win.warmPageFor(backend.shows.showIdAt(0));"
                    " if (!p) return 'no-page'; return p.coverProbe() })()").toString();
            };
            auto readyWith = [](const QString &probe, const QString &part) {
                return probe.indexOf(QLatin1String("nonempty=0")) < 0
                    && probe.indexOf(QLatin1String("ready=0")) < 0
                    && probe.contains(QLatin1String("image://covers/"))
                    && (part.isEmpty() || probe.contains(part));
            };
            // Launch refresh leaves image_path empty (feed art is
            // file:///nonexistent/...). Pre-warm first, then plant a cover so
            // the binding has to pick it up after coverRevision changes.
            t->eval("win.forgetAllWarm(); win.prewarmShow(backend.shows.showIdAt(0))");
            QCoreApplication::processEvents();
            t->expect(t->eval("pageKind === 'shelf' && win.warmHas(backend.shows.showIdAt(0)) && win.warmSpecCount === 1").toBool(),
                      "pre-warm creates a hidden page on the shelf");
            t->expect(t->eval("!win.warmPageFor(backend.shows.showIdAt(0)).visible").toBool(),
                      "a pre-warmed page stays hidden");
            t->expect(!readyWith(coverProbe(), QString()),
                      "a pre-warmed hidden page with no cover has empty row art");
            const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                + QStringLiteral("/covers");
            QDir().mkpath(dir);
            QImage img(32, 32, QImage::Format_RGB32);
            img.fill(QColor(200, 40, 40));
            const QString pathA = dir + QStringLiteral("/uitest-0.png");
            t->expect(img.save(pathA), "wrote a test show cover");
            const qint64 id0 = t->eval("backend.shows.showIdAt(0)").toLongLong();
            t->eval(QStringLiteral("backend.setShowCoverPath(%1, '%2')").arg(id0).arg(pathA));
            QCoreApplication::processEvents();
            const QString afterPlant = coverProbe();
            t->expect(readyWith(afterPlant, QStringLiteral("uitest-0.png")),
                      "planting a cover updates the hidden pre-warmed page");
            img.fill(QColor(40, 40, 200));
            const QString pathB = dir + QStringLiteral("/uitest-0b.png");
            t->expect(img.save(pathB), "wrote a replacement test show cover");
            t->eval(QStringLiteral("backend.setShowCoverPath(%1, '%2')").arg(id0).arg(pathB));
            QCoreApplication::processEvents();
            const QString afterChange = coverProbe();
            t->expect(readyWith(afterChange, QStringLiteral("uitest-0b.png"))
                          && !afterChange.contains(QStringLiteral("uitest-0.png"))
                          && afterChange != afterPlant,
                      "a changed cover path updates the hidden page's image source");
            t->eval("win.prewarmShow(2001); win.prewarmShow(2002); win.prewarmShow(2003)");
            t->expect(t->eval("win.warmSpecCount === 2 && !win.warmHas(backend.shows.showIdAt(0)) && !win.warmHas(2001) && win.warmHas(2002) && win.warmHas(2003)").toBool(),
                      "speculative pages are capped at 2, FIFO");
        }},
        {200, [t]() {
            t->eval("win.forgetAllWarm(); win.prewarmShow(backend.shows.showIdAt(0)); win.openShowPage(backend.shows.showIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'show' && win.warmHas(backend.shows.showIdAt(0)) && win.warmSpecCount === 0").toBool(),
                      "opening a pre-warmed show promotes it off the speculative list");
            t->eval("win.back(); win.forgetAllWarm()");
            t->eval("win.markShowPress(backend.shows.showIdAt(1))");
            t->expect(t->eval("win.warmHas(backend.shows.showIdAt(1)) && win.warmSpecCount === 1").toBool(),
                      "a left-press pre-warms at once");
            t->eval("win.cancelShowPress()");
            t->expect(t->eval("!win.warmHas(backend.shows.showIdAt(1)) && win.warmSpecCount === 0").toBool(),
                      "canceling a press drops the speculative page");
        }},
        {200, [t]() {
            t->eval("win.forgetAllWarm()");
            t->hover(t->centerOf("shelfView.coverItemAt(1)"));
        }},
        {250, [t]() {
            t->expect(t->eval("pageKind === 'shelf' && win.warmHas(backend.shows.showIdAt(1)) && win.warmSpecCount === 1").toBool(),
                      "hovering a tile for 200 ms pre-warms it");
            t->eval("win.forgetAllWarm()");
            t->click(t->centerOf("shelfView.coverItemAt(0)"), Qt::RightButton);
        }},
        {200, [t]() {
            t->expect(t->eval("!win.warmHas(backend.shows.showIdAt(0)) && win.warmSpecCount === 0").toBool(),
                      "a right-click does not pre-warm");
            t->eval("if (shelfView.coverMenuObject.visible) shelfView.coverMenuObject.close()");
            // Leave the tile so hoverIndex is -1; otherwise onKbdShowIdChanged
            // will not schedule a pre-warm. Move from 0 so the index actually changes.
            t->hover(QPointF(5, 5));
            t->eval("win.forgetAllWarm(); win.keyboardMode = true; win.navShown = true; shelfView.setNavIndex(0); shelfView.setNavIndex(1)");
        }},
        {250, [t]() {
            t->expect(t->eval("pageKind === 'shelf' && win.warmHas(backend.shows.showIdAt(1)) && win.warmSpecCount === 1").toBool(),
                      "keyboard focus resting on a tile pre-warms it");
            // Instant pages everywhere: EpisodeView, QueueView, SearchView, ExploreView, and Back/Forward.
            t->eval("win.forgetAllWarm(); win.openShowPage(backend.shows.showIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'show' && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: shelf->show switch stays under ceiling");
            t->eval("win.openEpisodePage(backend.episodesFor(backend.shows.showIdAt(0)).episodeIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'episode' && episodePage.coverSource.indexOf('image://covers/') === 0"
                              " && episodePage.coverStatus === Image.Ready"
                              " && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: EpisodeView paints memory-cached image://covers/ art fast");
            t->eval("episodePage.scrollY = 120; win.back()");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'show' && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500"
                              " && episodePage.scrollCache[backend.episodesFor(backend.shows.showIdAt(0)).episodeIdAt(0)] === 120").toBool(),
                      "instant-pages: back to Show is fast and preserves EpisodeView scroll position");
            t->eval("win.forward()");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'episode'").toBool(),
                      "instant-pages: forward returns to EpisodeView");
            t->eval("win.openEpisodePage(backend.episodesFor(backend.shows.showIdAt(1)).episodeIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'episode' && episodePage.scrollY === 0").toBool(),
                      "instant-pages: fresh episode starts scrolled at top");
            t->eval("while (win.pageKind !== 'shelf' && win.canGoBack) win.back(); win.forgetAllWarm();"
                    " var ep0 = backend.episodesFor(backend.shows.showIdAt(0)).episodeIdAt(0);"
                    " if (ep0) backend.addToQueue(ep0);"
                    " win.openQueuePage()");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'queue' && queuePage.firstRowCoverStatus() === Image.Ready"
                              " && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: QueueView renders queued cover via CoverImage fast");
            t->eval("win.forgetAllWarm(); win.openEpisodePage(backend.episodesFor(backend.shows.showIdAt(0)).episodeIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'episode' && win.warmShowCount === 0").toBool(),
                      "instant-pages: opening an episode directly from Queue does not create a spurious ShowView");
            t->eval("while (win.pageKind !== 'shelf' && win.canGoBack) win.back(); win.openSearchPage(backend.shows.showIdAt(0))");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'search' && librarySearch.scope === backend.shows.showIdAt(0)"
                              " && librarySearch.scopeTitle === 'Alpha Show'"
                              " && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: scoped Search opens fast with immediate scopeTitle");
            t->eval("win.back(); win.openSearchPage()");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'search' && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: unscoped Search opens fast");
            t->eval("win.back(); win.openExplorePage()");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'explore' && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: Explore opens fast");
            t->eval("win.back()");
        }},
        {200, [t]() {
            t->expect(t->eval("pageKind === 'shelf' && coverCache.lastPageSwitchMs() >= 0 && coverCache.lastPageSwitchMs() < 500").toBool(),
                      "instant-pages: returning to Shelf is fast");
            // Mark all podcasts as played: present in podcast menu, empty-space menu, and more menu.
            t->eval("shelfView.openCoverMenu(backend.shows.showIdAt(0), 'Alpha Show')");
        }},
        {400, [t]() {
            const QString findItem = QStringLiteral(
                "(function(m){ for (var i = 0; i < m.count; ++i) { var it = m.itemAt(i);"
                " if (it && it.text === 'Mark all podcasts as played') return it; } return null })");
            t->expect(t->eval("backend.totalUnheard > 0").toBool(),
                      "mark-all-podcasts: library has unplayed episodes initially");
            t->expect(t->eval(findItem + "(shelfView.coverMenuObject).enabled === true").toBool(),
                      "mark-all-podcasts: enabled in podcast right-click menu");
            t->eval("win.openPopup && win.openPopup.close(); shelfView.openEmptyMenu()");
        }},
        {400, [t]() {
            const QString findItem = QStringLiteral(
                "(function(m){ for (var i = 0; i < m.count; ++i) { var it = m.itemAt(i);"
                " if (it && it.text === 'Mark all podcasts as played') return it; } return null })");
            t->expect(t->eval(findItem + "(shelfView.coverMenuObject).enabled === true").toBool(),
                      "mark-all-podcasts: enabled in Shelf empty-space menu");
            t->expect(t->eval(findItem + "(shelfView.moreMenuObject).enabled === true").toBool(),
                      "mark-all-podcasts: enabled in Shelf top-right more menu");
            t->eval("win.openPopup && win.openPopup.close(); win.confirmMarkEverything()");
        }},
        {500, [t]() {
            t->expect(t->eval("confirmEverything && dialog.selectedIndex === 0 && dialog.startOnCancel"
                              " && dialog.destructive && dialog.actionTone.toString() === theme.urgent.toString()"
                              " && dialog.message === 'Mark every episode in both podcasts as played?'").toBool(),
                      "mark-all-podcasts: destructive dialog starts on Cancel with 'both' phrasing for 2 shows");
            t->eval("win.markEverythingCount = 1; win.markEverythingTitle = 'Alpha Show'");
            t->expect(t->eval("dialog.message === 'Mark every episode of Alpha Show as played?'").toBool(),
                      "mark-all-podcasts: 1-show phrasing names the podcast");
            t->eval("win.markEverythingCount = 3; win.markEverythingTitle = ''");
            t->expect(t->eval("dialog.message === 'Mark every episode in all 3 podcasts as played?'").toBool(),
                      "mark-all-podcasts: 3+-show phrasing uses 'all N podcasts'");
            t->eval("win.markEverythingCount = backend.showCount; win.markEverythingTitle = ''");
            t->key(Qt::Key_Escape);
        }},
        {400, [t]() {
            t->expect(t->eval("!confirmEverything && backend.totalUnheard > 0").toBool(),
                      "mark-all-podcasts: Escape cancels cleanly");
            t->eval("win.confirmMarkEverything()");
        }},
        {400, [t]() {
            t->eval("dialog.accepted()");
        }},
        {400, [t]() {
            const QString findItem = QStringLiteral(
                "(function(m){ for (var i = 0; i < m.count; ++i) { var it = m.itemAt(i);"
                " if (it && it.text === 'Mark all podcasts as played') return it; } return null })");
            t->expect(t->eval("!confirmEverything && backend.totalUnheard === 0").toBool(),
                      "mark-all-podcasts: confirming marks every episode played");
            t->expect(t->eval(findItem + "(shelfView.coverMenuObject).enabled === false"
                              " && " + findItem + "(shelfView.moreMenuObject).enabled === false").toBool(),
                      "mark-all-podcasts: menu items disable once caught up");
            // Transient surfaces: [tooltip] / [menu] shell.toml tokens & reduceMotion.
            themeWrite(QStringLiteral("colors.toml"),
                       QStringLiteral("mode = \"dark\"\naccent = \"#7aa2f7\"\nbackground = \"#1a1b26\"\n"
                                      "foreground = \"#c0caf5\"\nred = \"#f7768e\"\n"));
            themeWrite(QStringLiteral("shell.toml"),
                       QStringLiteral("[tooltip]\nbackground = \"#223344\"\nbackground-alpha = 0.85\n"
                                      "text = \"#ffeedd\"\nborder = \"#4488cc\"\nborder-alpha = 1.0\n"
                                      "[menu]\nbackground = \"#111822\"\nbackground-alpha = 1.0\n"
                                      "text = \"#e0e8f0\"\nborder = \"#55aaee\"\nborder-alpha = 1.0\n"
                                      "scrim = \"#0a0e14\"\nscrim-alpha = 0.65\n"
                                      "selected-background = \"#abcdef\"\nselected-background-alpha = 0.25\n"
                                      "selected-text = \"#ffaa22\"\n"
                                      "selected-border = \"#ff5511\"\nselected-border-alpha = 0.5\n"));
        }},
        {900, [t]() {
            t->expect(t->eval("theme.tooltipFg.toString() === '#ffeedd' && theme.tooltipBorder.toString() === '#4488cc'"
                              " && Math.abs(theme.tooltipBg.a - 0.85) < 0.02"
                              " && theme.menuBg.toString() === '#111822' && theme.menuFg.toString() === '#e0e8f0'"
                              " && theme.menuBorder.toString() === '#55aaee' && Math.abs(theme.menuScrim.a - 0.65) < 0.02"
                              " && theme.menuSelectedFg.toString() === '#ffaa22'"
                              " && Math.abs(theme.menuSelectedBg.a - 0.25) < 0.02"
                              " && Math.abs(theme.menuSelectedBorder.a - 0.5) < 0.02").toBool(),
                      "transient: [tooltip] and [menu] tokens and alphas load live");
            t->eval("theme.forceReduceMotion(true)");
            t->expect(t->eval("theme.reduceMotion && win.popupOpenMs === 0 && win.popupCloseMs === 0").toBool(),
                      "transient: reduceMotion drops open/close timings to 0 ms");
            t->eval("theme.forceReduceMotion(false)");
            t->expect(t->eval("!theme.reduceMotion && win.popupOpenMs === 180 && win.popupCloseMs === 120").toBool(),
                      "transient: animations:enabled uses 180 ms open and 120 ms close");
            // Open AddFeed modal and inspect modal scrim + AppTextField right-click TextFieldMenu.
            t->eval("win.addOpen = true");
        }},
        {300, [t]() {
            t->expect(t->eval("addOpen && dialog.color.toString() === theme.menuBg.toString()"
                              " && dialog.border.color.toString() === theme.menuBorder.toString()"
                              " && Math.abs(dialogScrim.color.a - 0.65) < 0.02").toBool(),
                      "transient: ConfirmDialog and scrim use [menu] tokens");
            t->eval("feedField.text = 'https://example.com/feed.xml'; feedField.selectAll()");
            t->contextMenu(t->centerOf("feedField"));
        }},
        {300, [t]() {
            t->expect(t->eval("feedField.contextMenu.opened && win.openPopup === feedField.contextMenu"
                              " && feedField.contextMenu.background.color.toString() === theme.menuBg.toString()"
                              " && feedField.contextMenu.itemAt(0).text === 'Cut'"
                              " && feedField.contextMenu.itemAt(0).shortcut === 'Ctrl+X'"
                              " && feedField.contextMenu.itemAt(0).enabled === true"
                              " && feedField.contextMenu.itemAt(1).text === 'Copy'"
                              " && feedField.contextMenu.itemAt(1).shortcut === 'Ctrl+C'"
                              " && feedField.contextMenu.itemAt(2).text === 'Paste'"
                              " && feedField.contextMenu.itemAt(2).shortcut === 'Ctrl+V'"
                              " && feedField.contextMenu.itemAt(4).text === 'Select all'"
                              " && feedField.contextMenu.itemAt(4).shortcut === 'Ctrl+A'").toBool(),
                      "transient: right-clicking AppTextField opens styled TextFieldMenu");
            t->key(Qt::Key_Escape);
        }},
        {250, [t]() {
            t->expect(t->eval("!feedField.contextMenu.opened && addOpen && feedField.activeFocus").toBool(),
                      "transient: first Esc closes only TextFieldMenu and restores field focus");
            t->key(Qt::Key_Escape);
        }},
        {250, [t]() {
            t->expect(t->eval("!addOpen").toBool(),
                      "transient: second Esc closes the AddFeed dialog");
            t->eval("shelfView.openCoverMenu(backend.shows.showIdAt(0), 'Alpha Show')");
        }},
        {300, [t]() {
            const int firstEnabled = t->eval("(function(){ var m = shelfView.coverMenuObject;"
                                             " for (var i = 0; i < m.count; ++i) if (m.isSelectable(i)) return i; return -1 })()").toInt();
            const int secondEnabled = t->eval("(function(){ var m = shelfView.coverMenuObject;"
                                              " for (var i = " + QString::number(firstEnabled + 1) + "; i < m.count; ++i)"
                                              "   if (m.isSelectable(i)) return i; return -1 })()").toInt();
            const int lastEnabled = t->eval("(function(){ var m = shelfView.coverMenuObject;"
                                            " for (var i = m.count - 1; i >= 0; --i) if (m.isSelectable(i)) return i; return -1 })()").toInt();
            const auto countActive = [t]() {
                return t->eval("(function(){ var m = shelfView.coverMenuObject;"
                               " var n = 0; for (var i = 0; i < m.count; ++i) if (m.itemAt(i).activeRow) ++n;"
                               " return n })()").toInt();
            };
            t->key(Qt::Key_End);
            const int endIdx = t->eval("shelfView.coverMenuObject.currentIndex").toInt();
            const int endAct = countActive();
            t->key(Qt::Key_Home);
            const int homeIdx = t->eval("shelfView.coverMenuObject.currentIndex").toInt();
            const int homeAct = countActive();
            t->key(Qt::Key_J);
            const int afterJ = t->eval("shelfView.coverMenuObject.currentIndex").toInt();
            const int jAct = countActive();
            t->key(Qt::Key_K);
            const int afterK = t->eval("shelfView.coverMenuObject.currentIndex").toInt();
            const int kAct = countActive();
            const bool ok = firstEnabled >= 0 && secondEnabled > firstEnabled && lastEnabled > secondEnabled
                && endIdx == lastEnabled && endAct == 1
                && homeIdx == firstEnabled && homeAct == 1
                && afterJ == secondEnabled && jAct == 1
                && afterK == firstEnabled && kAct == 1;
            if (!ok)
                qWarning() << "[uitest] AppMenu diag: first=" << firstEnabled << "second=" << secondEnabled
                           << "last=" << lastEnabled << "end=" << endIdx << endAct
                           << "home=" << homeIdx << homeAct << "j=" << afterJ << jAct
                           << "k=" << afterK << kAct;
            t->expect(ok, "transient: AppMenu j/k/Home/End keep a single unified activeRow");
            t->key(Qt::Key_Escape);
        }},
        {250, [t]() {
            t->eval("backend.setShelfView('gallery'); shelfView.moreMenuObject.popupAt(null)");
        }},
        {250, [t]() {
            t->frozenAt = t->eval("win.spaceToggleCount").toInt();
            t->expect(t->eval("shelfView.moreMenuObject.opened && win.openPopup === shelfView.moreMenuObject").toBool(),
                      "transient: moreMenu opened via popupAt");
            t->key(Qt::Key_J);
            t->key(Qt::Key_Space);
        }},
        {250, [t]() {
            t->expect(t->eval("!shelfView.moreMenuObject.opened && backend.shelfView === 'list'"
                              " && backend.playerStatus === 'stopped'").toBool()
                          && t->eval("win.spaceToggleCount").toInt() == t->frozenAt,
                      "transient: Space activates AppMenu row without toggling playback");
            t->eval("shelfView.moreMenuObject.popupAt(null)");
        }},
        {250, [t]() {
            t->expect(t->eval("shelfView.moreMenuObject.opened && shelfView.moreMenuObject.currentIndex === 0").toBool(),
                      "transient: moreMenu reopens on Gallery");
            t->key(Qt::Key_Return);
        }},
        {250, [t]() {
            t->expect(t->eval("!shelfView.moreMenuObject.opened && backend.shelfView === 'gallery'"
                              " && backend.playerStatus === 'stopped'").toBool()
                          && t->eval("win.spaceToggleCount").toInt() == t->frozenAt,
                      "transient: Return activates AppMenu row without toggling playback");
            t->eval("backend.setRate(1.0); playerBar.visible = true; playerBar.openSpeedPopup()");
        }},
        {250, [t]() {
            t->expect(t->eval("playerBar.speedPopupObject.opened && win.openPopup === playerBar.speedPopupObject").toBool(),
                      "transient: speedPopup opens and sets openPopup");
            t->key(Qt::Key_J);
            t->key(Qt::Key_Space);
        }},
        {250, [t]() {
            t->expect(t->eval("!playerBar.speedPopupObject.opened && Math.abs(backend.playerRate - 1.25) < 0.05"
                              " && backend.playerStatus === 'stopped'").toBool()
                          && t->eval("win.spaceToggleCount").toInt() == t->frozenAt,
                      "transient: Space activates speedPopup row without toggling playback");
            t->eval("playerBar.openSpeedPopup()");
        }},
        {250, [t]() {
            t->expect(t->eval("playerBar.speedPopupObject.opened").toBool(),
                      "transient: speedPopup reopens for Return check");
            t->key(Qt::Key_K);
            t->key(Qt::Key_Return);
        }},
        {250, [t]() {
            t->expect(t->eval("!playerBar.speedPopupObject.opened && Math.abs(backend.playerRate - 1.0) < 0.05"
                              " && backend.playerStatus === 'stopped'").toBool()
                          && t->eval("win.spaceToggleCount").toInt() == t->frozenAt,
                      "transient: Return activates speedPopup row without toggling playback");
            t->eval("playerBar.visible = Qt.binding(function() { return backend.playerEpisodeId !== 0 && !win.nowPlayingOpen })");
            t->key(Qt::Key_Space);
        }},
        {200, [t]() {
            t->expect(t->eval("win.spaceToggleCount").toInt() == t->frozenAt + 1,
                      "transient: Space resumes toggling playback once menus and popups close");
            t->eval("win.openExplorePage()");
            seedExplore(*t->engine, 4);
        }},
        {400, [t]() {
            t->hover(t->centerOf("explorePage.tileItemAt(0).coverArt"));
        }},
        {200, [t]() {
            t->expect(t->eval("!explorePage.tileItemAt(0).tipItem.visible").toBool(),
                      "transient: Explore tile AppTip waits before 400 ms delay");
        }},
        {350, [t]() {
            t->expect(t->eval("(function(){ var t0 = explorePage.tileItemAt(0), tip = t0.tipItem;"
                              " var txt = tip.text, iL = txt.indexOf('Latest '), iE = txt.indexOf('12 episodes'), iT = txt.indexOf('Technology');"
                              " return tip.visible && iL >= 0 && iE > iL && iT > iE })()").toBool(),
                      "transient: Explore tile AppTip shows Latest, episode count, and Category after 400 ms");
            const QPointF p0 = t->centerOf("explorePage.tileItemAt(0).coverArt");
            const double tipW = t->eval("explorePage.tileItemAt(0).tipItem.width").toDouble();
            const double winW = t->eval("win.width").toDouble();
            const double actualX = t->eval("explorePage.tileItemAt(0).mapToItem(null, explorePage.tileItemAt(0).tipItem.x, 0).x").toDouble();
            const double expectedX = qBound(8.0, p0.x() - tipW / 2.0, winW - tipW - 8.0);
            const double ty = t->eval("explorePage.tileItemAt(0).mapToItem(null, 0, explorePage.tileItemAt(0).tipItem.y).y").toDouble();
            const bool okPos = qAbs(actualX - expectedX) <= 3.0 && actualX >= 8.0 && ty > p0.y() && ty >= 8.0;
            if (!okPos)
                qWarning() << "[uitest] tip0 pos diag: p0=" << p0 << "tipW=" << tipW << "winW=" << winW
                           << "actualX=" << actualX << "expectedX=" << expectedX << "ty=" << ty;
            t->expect(okPos, "transient: Explore tile AppTip anchors below pointer and clamps inside window");
            t->savedTip = QPointF(t->eval("explorePage.tileItemAt(0).tipItem.x").toDouble(),
                                  t->eval("explorePage.tileItemAt(0).tipItem.y").toDouble());
            t->hover(p0 + QPointF(16, 8));
        }},
        {100, [t]() {
            const double tipX = t->eval("explorePage.tileItemAt(0).tipItem.x").toDouble();
            const double tipY = t->eval("explorePage.tileItemAt(0).tipItem.y").toDouble();
            const bool moved = t->eval("explorePage.tileItemAt(0).tipItem.anchorX !== explorePage.tileItemAt(0).tipItem.pinnedX"
                                       " && explorePage.tileItemAt(0).tipItem.anchorY !== explorePage.tileItemAt(0).tipItem.pinnedY").toBool();
            t->expect(t->eval("explorePage.tileItemAt(0).tipItem.visible").toBool()
                          && moved
                          && qAbs(tipX - t->savedTip.x()) < 0.5
                          && qAbs(tipY - t->savedTip.y()) < 0.5,
                      "transient: Explore tile AppTip stays pinned while pointer moves slightly on cover");
            t->hover(t->centerOf("explorePage.tileItemAt(1).coverArt") - QPointF(50, 40));
        }},
        {80, [t]() {
            t->expect(!t->eval("explorePage.tileItemAt(1).tipItem.visible").toBool(),
                      "transient: subsequent Explore tile hover starts cold (no immediate tip)");
            t->hover(t->centerOf("explorePage.tileItemAt(1).coverArt"));
        }},
        {200, [t]() {
            t->expect(t->eval("!explorePage.tileItemAt(0).tipItem.visible"
                              " && !explorePage.tileItemAt(1).tipItem.visible").toBool(),
                      "transient: subsequent Explore tile AppTip still waits 400 ms after previous hover");
        }},
        {350, [t]() {
            const QPointF p1 = t->centerOf("explorePage.tileItemAt(1).coverArt");
            const double tip1W = t->eval("explorePage.tileItemAt(1).tipItem.width").toDouble();
            const double winW = t->eval("win.width").toDouble();
            const double cx1 = t->eval("explorePage.tileItemAt(1).mapToItem(null, explorePage.tileItemAt(1).tipItem.x, 0).x"
                                       " + explorePage.tileItemAt(1).tipItem.width / 2").toDouble();
            const double ty1 = t->eval("explorePage.tileItemAt(1).mapToItem(null, 0, explorePage.tileItemAt(1).tipItem.y).y").toDouble();
            const double expectedCx1 = qBound(8.0, p1.x() - tip1W / 2.0, winW - tip1W - 8.0) + tip1W / 2.0;
            const bool okSettled = t->eval("!explorePage.tileItemAt(0).tipItem.visible"
                                           " && explorePage.tileItemAt(1).tipItem.visible"
                                           " && explorePage.tileItemAt(1).tipItem.text.indexOf('13 episodes') >= 0").toBool()
                && qAbs(cx1 - expectedCx1) <= 3.0 && ty1 > p1.y();
            if (!okSettled)
                qWarning() << "[uitest] tip1 settled diag: p1=" << p1 << "tip1W=" << tip1W
                           << "cx1=" << cx1 << "expectedCx1=" << expectedCx1 << "ty1=" << ty1
                           << "t0vis=" << t->eval("explorePage.tileItemAt(0).tipItem.visible").toBool()
                           << "t1vis=" << t->eval("explorePage.tileItemAt(1).tipItem.visible").toBool()
                           << "pinned=" << t->eval("explorePage.tileItemAt(1).tipItem.pinnedX + ',' + explorePage.tileItemAt(1).tipItem.pinnedY").toString();
            t->expect(okSettled, "transient: subsequent Explore tile AppTip opens after 400 ms centered at settled pointer");
            const bool hasExitFade = t->eval("explorePage.tileItemAt(1).tipItem.exit !== null").toBool();
            t->eval("theme.forceReduceMotion(true)");
            const bool noExitFade = t->eval("explorePage.tileItemAt(1).tipItem.exit === null").toBool();
            t->eval("theme.forceReduceMotion(false)");
            t->expect(hasExitFade && noExitFade,
                      "transient: AppTip uses exit fade normally and disables motion under reduceMotion");
            t->eval("explore.openPreview(0)");
        }},
        {300, [t]() {
            const double expectedH = t->eval("Math.min(explorePage.height - 48,"
                                             " Math.max(Math.round(480 * theme.textScale), Math.round(explorePage.height * 0.78)))").toDouble();
            const double actualH = t->eval("explorePage.previewCardHeight").toDouble();
            const bool metaOrder = t->eval("(function(){ var txt = explorePage.previewMetaText;"
                                           " var iL = txt.indexOf('Latest '), iE = txt.indexOf('12 episodes'), iT = txt.indexOf('Technology');"
                                           " return iL >= 0 && iE > iL && iT > iE })()").toBool();
            t->expect(qAbs(actualH - expectedH) < 1.0 && !t->eval("explorePage.tileItemAt(1).tipItem.visible").toBool() && metaOrder,
                      "transient: Explore preview keeps fixed proportional height, hides tile tip, and matches metadata order");
            const double subW = t->eval("explorePage.previewSubscribeItem.width").toDouble();
            t->eval("explorePage.previewSubscribeItem.busy = true");
            const double subBusyW = t->eval("explorePage.previewSubscribeItem.width").toDouble();
            const bool busyShown = t->eval("explorePage.previewSubscribeItem.busyMarkItem.visible"
                                           " && explorePage.previewSubscribeItem.busyMarkItem.Accessible.name === 'Loading'").toBool();
            t->eval("explorePage.previewSubscribeItem.busy = false");
            t->expect(qAbs(subBusyW - subW) < 0.5 && busyShown,
                      "transient: BusyMark inside busy IconButton keeps fixed width and exposes Accessible.name");
            t->key(Qt::Key_Escape);
        }},
        {250, [t]() {
            t->expect(t->eval("!explore.previewOpen").toBool(), "transient: preview closed before busy badge check");
            // 1. Subscribe badge stays enabled for tip hover; busy badge absorbs clicks without opening preview.
            t->eval("explorePage.tileItemAt(0).subscribeItem.busy = true");
            t->expect(t->eval("!explorePage.tileItemAt(0).subscribeItem.busyMarkItem.visible"
                              " && explorePage.tileItemAt(0).subscribeItem.enabled"
                              " && explorePage.tileItemAt(0).subscribeItem.effectiveGlyph.toString() === theme.muted.toString()").toBool(),
                      "transient: busy subscribe badge keeps a dimmed glyph, no Braille, and stays enabled");
            t->click(t->centerOf("explorePage.tileItemAt(0).subscribeItem"), Qt::LeftButton);
        }},
        {300 + t->dwellMs, [t]() {
            t->expect(t->eval("!explore.previewOpen").toBool(),
                      "transient: clicking busy subscribe badge swallows click instead of opening preview");
            t->eval("explorePage.tileItemAt(0).subscribeItem.busy = false");
            t->eval("explorePage.tileItemAt(0).subscribeItem.tip = 'Subscribed'");
            t->hover(t->centerOf("explorePage.tileItemAt(0).subscribeItem"));
        }},
        {450, [t]() {
            t->expect(t->eval("explorePage.tileItemAt(0).subscribeItem.tipItem.visible"
                              " && explorePage.tileItemAt(0).subscribeItem.tipItem.text === 'Subscribed'").toBool(),
                      "transient: subscribe badge shows 'Subscribed' tooltip cleanly");
            // 2. Busy play/pause button stays clickable during loading/buffering.
            t->eval("playerBar.visible = true; playerBar.playButtonItem.busy = true");
        }},
        {100, [t]() {
            t->expect(t->eval("!playerBar.playButtonItem.busyMarkItem.visible"
                              " && playerBar.playButtonItem.effectiveGlyph.toString() === theme.foreground.toString()"
                              " && playerBar.playButtonItem.busyClickable === true").toBool(),
                      "transient: busy play button keeps a bright glyph, no Braille, and stays clickable");
            t->frozenAt = t->eval("playerBar.playClickCount").toInt();
            t->click(t->centerOf("playerBar.playButtonItem"), Qt::LeftButton);
        }},
        {300 + t->dwellMs, [t]() {
            t->expect(t->eval("playerBar.playClickCount").toInt() == t->frozenAt + 1,
                      "transient: clicking busy play/pause button still toggles playback");
            t->eval("playerBar.playButtonItem.busy = false");
            t->eval("playerBar.visible = Qt.binding(function() { return backend.playerEpisodeId !== 0 && !win.nowPlayingOpen })");
            themeRemove();
        }},
    };
    t->run(0);
}
