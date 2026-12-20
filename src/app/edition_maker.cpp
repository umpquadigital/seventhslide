#include "edition_maker.hpp"

#include "entry_error.hpp"
#include "off_gui.hpp"
#include "open_library.hpp"
#include "refusals.hpp"

#include <seventhslide/db/schema.hpp>

#include <exception>
#include <optional>
#include <utility>

namespace seventhslide::app {

EditionMaker::EditionMaker(OpenLibrary& library, Pieces pieces, QObject* parent)
    : QObject(parent), library_(library), pieces_(std::move(pieces))
{
    pool_.setMaxThreadCount(1);
}

EditionMaker::~EditionMaker() = default;

void EditionMaker::make(std::int64_t program_id, const std::string& machine, Made done)
{
    const auto refuse = [&](QString why) {
        QMetaObject::invokeMethod(
            this, [done = std::move(done), why = std::move(why)] { done(nullptr, why); }, Qt::QueuedConnection);
    };
    auto* db = library_.database();
    if (db == nullptr) {
        refuse(refusal::no_library());
        return;
    }
    std::optional<signage::EditionContent> content;
    std::string uid;
    std::filesystem::path pieces;
    try {
        content = signage::read_edition_content(*db, program_id, machine);
        uid = db::library_uid(*db);
        pieces = pieces_ ? pieces_(uid) : std::filesystem::path();
    } catch (const std::exception& ex) {
        refuse(report_entry_error(__func__, ex));
        return;
    }
    if (!content) {
        refuse(refusal::program_gone());
        return;
    }
    run_off_gui(
        this, pool_,
        [content = std::move(*content), uid, machine, media = library_.media_root(), pieces] {
            return std::make_shared<const signage::Edition>(
                signage::make_edition(content, uid, machine, signage::digests_in(media, pieces)));
        },
        [done = std::move(done)](const OffGui<std::shared_ptr<const signage::Edition>>& made) {
            done(made.value.value_or(nullptr), made.error_text("make an edition"));
        });
}

}  // namespace seventhslide::app
