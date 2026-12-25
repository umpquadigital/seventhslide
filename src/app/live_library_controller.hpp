#pragma once

// The Live tab: the live sources found now (NDI on the network, capture
// devices and DeckLink inputs on this computer) and the streams added by
// hand, each with a still of its picture as its thumbnail, and its frame rate
// and its size once they are known. It makes what a rundown row or
// a live item showing a source carries (``item_data``); LiveController plays
// it and the rundown controller adds it as a row. Sources are looked for every second while the tab shows, off
// the GUI thread (listing devices can take a while). Each still is taken
// once each time the tab shows: from the source's picture when it is live,
// else from a preview stream opened for it and closed as soon as it has one.
// Found sources are not saved; a service remembers a source by its kind and
// name. While a signage program is open, the list is what a signage machine
// can show: this computer's capture devices and DeckLink inputs give way to
// the program's device specific live sources, named by hand, which a machine
// shows with a device of its own picked as the program is sent to it. The API
// lists the library's own all the while (``library_sources``).
// SessionFacade owns one and exposes it as ``session.liveLibrary``.

#include "live_receiver.hpp"
#include "live_source_list_model.hpp"

#include <seventhslide/model/live_source.hpp>

#include <QtQml/qqmlregistration.h>
#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::render {
class NdiFinder;
}

namespace seventhslide::app {

class LiveSources;
class OpenLibrary;

class LiveLibraryController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// ``[{kind, kindLabel, name, key, url, detail, live, signal}]``: the
    /// sources found now, grouped by kind (NDI, capture devices, DeckLink
    /// inputs), by name. ``url``: a stream's address, empty for the others.
    /// ``detail``: "1080p, 59.94 fps" (as received in full; an
    /// NDI source's once it is looked at so). ``signal``: ``ok`` when
    /// its picture last came, ``lost`` when it did not, empty before it is
    /// known.
    Q_PROPERTY(QVariantList sources READ sources NOTIFY sourcesChanged)
    /// ``sources`` that ``search`` matches (db::SearchQuery, by name), as the
    /// tab lists them.
    Q_PROPERTY(seventhslide::app::LiveSourceListModel* rows READ rows CONSTANT)
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    /// Look for sources (the Live tab is showing, or a remote has read the
    /// list lately: keep_searching_for); otherwise the list rests. Written by
    /// the tab; read, it says whether sources are looked for at all.
    Q_PROPERTY(bool searching READ searching WRITE setSearching NOTIFY searchingChanged)
    /// Why no sources can be found (no NDI runtime); empty when they can.
    Q_PROPERTY(QString unavailable READ unavailable CONSTANT)
    /// A signage program is open: the list is a signage machine's (see the
    /// top). Set by SessionFacade.
    Q_PROPERTY(bool signage READ signage NOTIFY signageChanged)

public:
    /// What finds the sources on the network now.
    using Finder = std::function<std::vector<model::LiveSource>()>;

    /// Streams added by hand are kept in ``library``'s settings.
    /// ``live_sources`` are the sources live, for their size and their signal;
    /// they outlive this.
    LiveLibraryController(OpenLibrary& library, LiveSources& live_sources, QObject* parent = nullptr);
    ~LiveLibraryController() override;

    /// Tests: find with ``finder`` (and say nothing is missing); on the GUI
    /// thread, unless ``in_background`` (as the app's own finder is).
    void set_finder(Finder finder, bool in_background = false);
    /// How the thumbnails' preview streams are received.
    void set_receiver_factory(LiveReceiverFactory factory);
    /// The thumbnail of source ``key``; null until its first picture.
    [[nodiscard]] QImage thumbnail(const QString& key) const;
    /// Counts each time some thumbnail changed (thumbnailsChanged), so a
    /// remote can name the pictures it has.
    [[nodiscard]] std::uint64_t thumbnails_revision() const noexcept { return thumbs_revision_; }
    /// Look for sources for ``lease`` from now, whether or not the tab shows
    /// (a web remote's Live tab, which reads the list again within it). A
    /// later call starts the lease again.
    void keep_searching_for(std::chrono::milliseconds lease);
    /// Preview streams open (tests).
    [[nodiscard]] std::size_t previews() const noexcept { return previews_.size(); }
    /// An NDI source is being looked at in full, for its quality.
    [[nodiscard]] bool measuring() const noexcept { return measuring_.has_value(); }
    /// Looking for sources off the GUI thread now (tests).
    [[nodiscard]] bool scanning() const noexcept { return scanning_; }

    /// At most this many preview streams are open at once.
    static constexpr std::size_t k_max_previews = 16;
    /// A preview stream with no picture by then is closed, and its source
    /// left without a still until the tab shows again.
    static constexpr int k_still_wait_ms = 10000;
    /// A thumbnail's size (16:9; the picture contained).
    static constexpr int k_thumb_w = 320;
    static constexpr int k_thumb_h = 180;

    [[nodiscard]] QVariantList sources() const;
    /// The same of the library's own, whether or not a signage program is
    /// open: what the API lists.
    [[nodiscard]] QVariantList library_sources() const;
    [[nodiscard]] LiveSourceListModel* rows() noexcept { return &rows_; }
    [[nodiscard]] QString search() const { return search_; }
    void setSearch(const QString& search);
    [[nodiscard]] bool searching() const noexcept { return searching_; }
    void setSearching(bool searching);
    [[nodiscard]] QString unavailable() const;
    [[nodiscard]] bool signage() const noexcept { return signage_; }
    void set_signage(bool signage);

    /// Look again now (the tab's refresh, and the poll). The list changes
    /// when what is found comes back.
    Q_INVOKABLE void refresh();
    /// The data a rundown row or a live item showing source ``name`` of
    /// ``kind`` carries; a stream is named by its address. Nullopt when it
    /// names no source.
    [[nodiscard]] std::optional<nlohmann::json> item_data(const QString& kind,
                                                          const QString& name) const;
    /// The saved stream the API names ``id`` (model::live_source_id); none for
    /// one that is not saved.
    [[nodiscard]] std::optional<model::LiveSource> stream_by_id(std::string_view id) const;

    // --- streams added by hand ---
    /// The address ``text`` stands for, as it would be saved; empty when it
    /// is not a stream's.
    Q_INVOKABLE QString streamUrlFromText(const QString& text) const;
    /// Save a stream: new (``old_url`` empty) or over the one at ``old_url``.
    /// Returns ``{key}``, or ``{error}`` saying why not.
    Q_INVOKABLE QVariantMap saveStream(const QString& old_url, const QString& name,
                                       const QString& url);
    /// Forget the stream at ``url``. Returns why not; empty when it went.
    Q_INVOKABLE QString deleteStream(const QString& url);

    // --- device specific live sources (a signage program's) ---
    /// Name a new one ``name``. Returns ``{key}``, or ``{error}`` saying why
    /// not.
    Q_INVOKABLE QVariantMap addDeviceSpecific(const QString& name);
    /// Forget the one named ``name``. Returns why not; empty when it went.
    Q_INVOKABLE QString deleteDeviceSpecific(const QString& name);

signals:
    void sourcesChanged();
    void searchChanged();
    void searchingChanged();
    void signageChanged();
    /// Some thumbnail has a new picture.
    void thumbnailsChanged();
    void errorOccurred(const QString& message);

private:
    /// What the finder found last and the sources kept, in the list's order:
    /// a signage machine's with ``signage``, else the library's.
    [[nodiscard]] std::vector<model::LiveSource> listed(bool signage) const;
    /// ``sources`` as ``rows`` shows them.
    [[nodiscard]] std::vector<LiveSourceListModel::Row> source_rows(
        const std::vector<model::LiveSource>& sources) const;
    /// ``sources`` as the property of that name gives them.
    [[nodiscard]] QVariantList source_maps(const std::vector<model::LiveSource>& sources) const;
    /// ``rows`` from the sources and the search, as they are now.
    void update_rows();
    /// Take the list as it is now (``listed``).
    void take_found();
    /// Take a still of each source found without one this showing: from its
    /// picture when it is live, else from a preview stream (up to the
    /// limit). Close the preview streams with a still, of sources gone or
    /// live, or of the tab hidden.
    void take_stills();
    /// ``take_stills`` soon, once: a preview stream has a picture.
    void take_stills_soon();
    [[nodiscard]] QString detail_of(const model::LiveSource& source) const;
    /// NDI's preview stream is smaller than the source: once its still is
    /// taken, each is looked at in full until its first picture, one at a
    /// time, for its size. Whether a size was learned.
    bool measure();
    /// What ``sources`` says of a source's signal.
    [[nodiscard]] QString signal_of(const std::string& key) const;
    /// Whether that changed it.
    bool set_signal(const std::string& key, bool ok);
    /// The sources of ``kind``, streams or device specific ones, that the
    /// library keeps.
    [[nodiscard]] std::vector<model::LiveSource> saved(std::string_view kind) const;
    void save(std::string_view kind, const std::vector<model::LiveSource>& sources);
    /// Start or stop looking, as the tab and the lease say together.
    void update_searching();
    /// A source as the operator names it in a call: a stream by its address.
    [[nodiscard]] model::LiveSource source_from(const QString& kind, const QString& name) const;

    OpenLibrary& library_;
    LiveSources& live_sources_;
    Finder finder_;
    bool own_finder_ = true;
    bool in_background_ = true;
    std::unique_ptr<render::NdiFinder> ndi_;
    /// What the finder found last, and the one thread that looks. The thread
    /// stays from one poll's search to the next; the pool lets it go once no
    /// search has come for 30 s.
    std::vector<model::LiveSource> scanned_;
    QThreadPool scan_;
    bool scanning_ = false;
    /// Counts finders set: a search's findings are taken only by the finder
    /// that made them.
    std::uint64_t finder_generation_ = 0;
    std::vector<model::LiveSource> found_;
    bool signage_ = false;
    LiveReceiverFactory factory_;
    struct Preview {
        std::unique_ptr<LiveReceiver> receiver;
        QElapsedTimer opened;
    };
    std::map<std::string, Preview> previews_;
    struct Measuring {
        std::string key;
        std::unique_ptr<LiveReceiver> receiver;
        QElapsedTimer opened;
    };
    std::optional<Measuring> measuring_;
    /// Sources measured this showing (or that gave no picture in time).
    std::set<std::string> measured_;
    /// Each source's picture size, as last received in full.
    std::map<std::string, QSize> sizes_;
    std::map<std::string, QImage> thumbnails_;
    /// Sources with a still this showing, and those whose preview stream
    /// gave none in time.
    std::set<std::string> stilled_;
    std::set<std::string> given_up_;
    /// Each source's signal as last seen: a picture came (true) or did not.
    std::map<std::string, bool> signal_;
    /// Each source's frame rate, as its preview stream said.
    std::map<std::string, double> rates_;
    bool stills_due_ = false;
    LiveSourceListModel rows_;
    QString search_;
    /// Each source's detail as last told, to tell when it changes.
    QStringList details_;
    /// Whether sources are looked for: the tab shows, or the lease runs.
    bool searching_ = false;
    bool tab_searching_ = false;
    QTimer lease_;
    std::uint64_t thumbs_revision_ = 0;
    QTimer poll_;
};

} // namespace seventhslide::app
