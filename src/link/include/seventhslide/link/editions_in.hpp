#pragma once

// The Sends a signage machine is offered (``signage/send.hpp``), and the
// editions they send as they arrive, kept in its folder:
//
//   sends.json         the newest Send taken of each library, sealed, and
//                      whether the machine has done as it says
//   <hash>/index.json  the index of an edition taken
//   parts/<sha256>     an edition's part, checked against its name
//   files/<root>       a media file or font file, by its root
//                      (``sync/media_pieces.hpp``)
//
// Every computer of a library hands on its newest Send for the machine
// (``Peer::send_offered``), so the same Send comes from many, and an older
// one may come after a newer. The newest of all (``signage::newer``) is
// taken; one no newer than the one taken changes nothing, but is another way
// to its edition. One dated too far past this computer's clock
// (``signage::is_ahead``) waits until it is not, while the computer that
// offers it offers no other. A Stop taken is said at once (``stopped``).
//
// An edition taken is fetched for what it lacks here (``Peer::fetch_edition``)
// over one of the connections it was offered over at a time. What that one
// has not got, or stops sending, comes from the others; one that sent what is
// no part of it, or nothing, is asked again after ``k_retry_ms``, as is all
// of it after this machine could not keep what came (``failed``). What comes
// is written off the window's thread, a part only once its bytes are what its
// name says, a file moved here from where the link put it (the library's
// media folder). Parts and files are shared by every edition: one fetched
// once is never fetched again. Once all of it is here, it has ``arrived``; a
// Send taken in place of one being fetched ends that fetch.
//
// A Send taken is the machine's to do until it says it has (``done``): one
// taken before it stopped is gone on with (``resume``), as is one it could
// not play, whatever of it was found missing fetched again.
//
// Seam: Qt Core, the file system.

#include "seventhslide/link/peer.hpp"
#include "seventhslide/signage/edition.hpp"
#include "seventhslide/signage/send.hpp"

#include <QDeadlineTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThreadPool>
#include <QTimer>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::link {

class EditionsIn final : public QObject {
    Q_OBJECT
public:
    /// How often a Send that waits is looked at again.
    static constexpr int k_wait_look_ms = 60 * 1000;
    /// How long after something failed it is tried again.
    static constexpr int k_retry_ms = 60 * 1000;

    /// The folder ``folder`` holds the Sends taken, the parts and the files.
    explicit EditionsIn(std::filesystem::path folder, QObject* parent = nullptr);
    ~EditionsIn() override;
    EditionsIn(const EditionsIn&) = delete;
    EditionsIn& operator=(const EditionsIn&) = delete;

    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }
    /// Where part ``sha256`` is kept under ``folder``.
    [[nodiscard]] static std::filesystem::path part_path(const std::filesystem::path& folder, std::string_view sha256);
    /// Where the file of root ``root`` is kept under ``folder``.
    [[nodiscard]] static std::filesystem::path file_path(const std::filesystem::path& folder, std::string_view root);

    /// Where the index of edition ``hash`` is kept under ``folder``.
    [[nodiscard]] static std::filesystem::path index_path(const std::filesystem::path& folder, std::string_view hash);
    /// The index of edition ``hash`` kept under ``folder``; none when it is
    /// not there, or cannot be read.
    [[nodiscard]] static std::optional<signage::EditionIndex> read_index(const std::filesystem::path& folder,
                                                                         const std::string& hash);

    /// ``from``, a computer of ``send``'s library, offered it (checked by
    /// ``Peer``), with its edition's ``index`` (none for a Stop). ``media`` is
    /// the library's media folder here, where the link puts files.
    void offered(Peer& from, const signage::SealedSend& send, const std::optional<signage::EditionIndex>& index,
                 const std::filesystem::path& media);
    /// Go on with the Send of ``library`` taken, if the machine has not done
    /// as it says and it is not on its way: ``arrived`` again, once all of
    /// it is here. ``media`` is the library's media folder here.
    void resume(const std::string& library, const std::filesystem::path& media);
    /// The machine plays what Send ``send`` of ``library`` sends.
    void done(const std::string& library, const std::string& send);
    /// Part ``sha256`` of edition ``hash`` of ``library`` came from ``from``:
    /// kept, if it is what its name says.
    void part_came(Peer& from, const std::string& library, const std::string& hash, const std::string& sha256,
                   std::shared_ptr<const std::string> text);
    /// File ``path`` of edition ``hash`` of ``library`` came, checked, into
    /// the library's media folder ``media``: moved into the folder by
    /// digest. No hash: of an edition no longer fetched, let go of.
    void file_came(const std::string& library, const std::string& hash, const std::string& path,
                   const std::filesystem::path& media);
    /// All asked of edition ``hash`` of ``library`` over ``over`` came, but
    /// the files it has not got. What is still to come goes on from another
    /// computer offering it, or waits for one.
    void ended(const Peer& over, const std::string& library, const std::string& hash,
               const std::set<std::string>& lacking);
    /// What is still to come of edition ``hash`` of ``library`` will not come
    /// over ``over``: ``why``. It goes on likewise.
    void lost(const Peer& over, const std::string& library, const std::string& hash, const QString& why);
    /// This machine left ``library``: its Sends are let go of.
    void forget(const std::string& library);

    /// The newest Send of ``library`` taken; none before any.
    [[nodiscard]] std::optional<signage::Send> taken(const std::string& library) const;
    /// How much of the edition of ``library`` on its way has come: ``{send,
    /// hash, parts, files, of_parts, of_files, source}`` with how many of
    /// each are still to come, and whether a computer is sending it now; or
    /// ``{waits: <sent_at>}`` for a Send dated ahead of this clock; null for
    /// neither.
    [[nodiscard]] nlohmann::json progress(const std::string& library) const;

signals:
    /// The edition ``send`` sends (``index``) is all here.
    void arrived(const std::string& library, const seventhslide::signage::Send& send,
                 const seventhslide::signage::EditionIndex& index);
    /// ``send``, a Stop, was taken.
    void stopped(const std::string& library, const seventhslide::signage::Send& send);
    /// Edition ``hash`` of ``library`` could not be kept here: ``why``. It is
    /// tried again.
    void failed(const std::string& library, const std::string& hash, const QString& why);
    /// More of an edition came, or what it comes from changed.
    void progressed(const std::string& library);

private:
    struct Taken {
        signage::SealedSend send;
        /// The machine has done as it says (always, for a Stop).
        bool done = false;
    };
    struct Waiting {
        signage::SealedSend send;
        std::optional<signage::EditionIndex> index;
        QPointer<Peer> from;
        std::filesystem::path media;
    };
    /// A connection the Send taken was offered over.
    struct Source {
        QPointer<Peer> peer;
        /// The files the other end has not got, by path.
        std::set<std::string> lacks;
        /// Not asked before this: it sent something else, or nothing.
        QDeadlineTimer not_before;
    };
    struct Incoming {
        signage::Send send;
        signage::EditionIndex index;
        /// The connection it is fetched over; null while it is over none.
        QPointer<Peer> peer;
        std::filesystem::path media;
        /// Still to come: parts by SHA-256 (their sizes), files by path
        /// (their roots and sizes).
        std::map<std::string, std::int64_t> parts;
        std::map<std::string, db::MediaDigest> files;
        /// Of those, what came and is being written here, by the same names:
        /// not asked for again meanwhile.
        std::set<std::string> keeping;
        /// What is lacking is being looked for (``look``).
        bool looking = false;
        /// What came could not be kept: fetched again after ``k_retry_ms``.
        bool held = false;
    };
    struct Library {
        std::optional<Taken> taken;
        std::optional<Waiting> waiting;
        /// Of the Send taken.
        std::vector<Source> sources;
        std::optional<Incoming> in;
    };
    /// Take ``send``: the newest of its library.
    void take(Peer* from, const signage::SealedSend& send, const std::optional<signage::EditionIndex>& index,
              const std::filesystem::path& media);
    /// ``from`` offers the Send of ``lib`` taken.
    static void add_source(Library& lib, Peer& from);
    /// Fetch the edition (``index``) ``send``, the Send taken, sends, for
    /// what it lacks here.
    void begin(const signage::Send& send, const signage::EditionIndex& index, const std::filesystem::path& media);
    /// Fetch what is still to come over the next connection that has any of
    /// it, or none.
    void next_way(const std::string& library);
    /// Go on another way, if edition ``in`` of ``library`` is fetched over
    /// ``over``.
    void leave(const std::string& library, Incoming& in, const Peer& over);
    /// Fetch nothing of ``library`` over the connection it is fetched over.
    void end_fetch(const std::string& library);
    /// Ask nothing of ``library`` over ``over`` for ``k_retry_ms``.
    void hold_source(const std::string& library, const Peer& over);
    /// What came of ``library`` could not be kept: ``why``.
    void hold(const std::string& library, const QString& why);
    void try_again();
    /// The edition of ``library`` on its way; null for none.
    [[nodiscard]] Incoming* incoming(const std::string& library);
    /// Likewise, if it is ``hash``.
    [[nodiscard]] Incoming* current(const std::string& library, const std::string& hash);
    /// Look for what of ``library``'s edition is not here, then fetch it.
    void look(const std::string& library);
    /// Tell of ``library``'s edition once nothing of it is still to come:
    /// whether nothing is.
    bool arrive_if_whole(const std::string& library);
    /// Take each Send that waits whose time has come.
    void look_at_waiting();
    void load();
    void save() const;

    std::filesystem::path folder_;
    std::map<std::string, Library> libraries_;
    QTimer wait_look_;
    QTimer retry_;
    /// Parts and files are written here, one at a time.
    QThreadPool pool_;
};

}  // namespace seventhslide::link
