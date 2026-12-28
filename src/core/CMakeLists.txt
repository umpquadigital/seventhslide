include(FetchContent)

# Each by its release's own file and that file's SHA-256
# (tools/fetch_pinned.py): both parse what other people send.
FetchContent_Declare(
    nlohmann_json
    URL      https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
)
FetchContent_MakeAvailable(nlohmann_json)

FetchContent_Declare(
    pugixml
    URL      https://github.com/zeux/pugixml/releases/download/v1.14/pugixml-1.14.tar.gz
    URL_HASH SHA256=2f10e276870c64b1db6809050a75e11a897a8d7456c4be5c6b2e35a11168a015
)
FetchContent_MakeAvailable(pugixml)

# seventhslide_core - UI-agnostic domain library.
# No QML / Qt Quick imports (docs/CODING.md).

add_library(seventhslide_core STATIC
    util/atomic_file.cpp
    util/crc32.cpp
    util/error_text.cpp
    util/file_copy.cpp
    util/file_lock.cpp
    util/file_name.cpp
    util/hash.cpp
    util/read_file.cpp
    util/serial_worker.cpp
    util/text_encoding.cpp
    util/zip_reader.cpp
    util/zip_writer.cpp

    json/parse.cpp

    geom/canvas_presets.cpp
    geom/shape_path.cpp

    platform/computer_name.cpp
    platform/library_search.cpp
    platform/paths.cpp
    platform/quit_on_signals.cpp
    platform/since_boot.cpp
    platform/tools.cpp

    media/audio_levels.cpp
    media/convert.cpp
    media/media_player.cpp
    media/ytdlp.cpp

    music/chord.cpp
    music/key.cpp
    music/note.cpp
    music/transpose.cpp

    crypto/encoding.cpp
    crypto/minisign.cpp
    crypto/password_box.cpp
    crypto/random.cpp
    crypto/sha256.cpp
    crypto/signing.cpp

    exchange/adapt.cpp
    exchange/bundle.cpp
    exchange/bundle_io.cpp

    fonts/font_file.cpp
    fonts/font_registry.cpp

    library/api_token_store.cpp
    library/audio_mix_store.cpp
    library/cloud_folder.cpp
    library/computer_key.cpp
    library/console_store.cpp
    library/destination_store.cpp
    library/library.cpp
    library/machine_store.cpp
    library/per_library_store.cpp
    library/store_file.cpp
    library/timer_run_store.cpp

    update/releases.cpp
    update/signed_release.cpp
    update/staged_update.cpp
    update/update_hours.cpp
    update/update_settings.cpp

    model/action.cpp
    model/app_settings.cpp
    model/audio_fades.cpp
    model/author.cpp
    model/content.cpp
    model/library.cpp
    model/live_source.cpp
    model/machine_settings.cpp
    model/output_config.cpp
    model/output_library.cpp
    model/rich_text.cpp
    model/rich_text_edit.cpp
    model/rich_text_import.cpp
    model/section.cpp
    model/signage_machine.cpp
    model/signage_program.cpp
    model/songbook.cpp
    model/stack.cpp
    model/static_media.cpp
    model/timer.cpp
    model/transition.cpp
    model/web_page.cpp

    parse/bible.cpp
    parse/bible_osis.cpp
    parse/feed.cpp
    parse/lyrics_blocks.cpp
    parse/section_labels.cpp
    parse/song_chordpro.cpp
    parse/song_import.cpp
    parse/song_opensong.cpp
    parse/song_sections.cpp
    parse/song_text.cpp
    parse/song_usr.cpp
    parse/song_xml.cpp
    parse/song_xml_write.cpp
    parse/verse_ref.cpp
    parse/xml_text.cpp

    canvas/interact.cpp
    canvas/layout.cpp
    canvas/clock_timer.cpp
    canvas/scroll.cpp
    canvas/text_link.cpp
    canvas/object.cpp
    canvas/parts.cpp

    layout/background_fill.cpp
    layout/chords.cpp
    layout/editor_html.cpp
    layout/overlay_layout.cpp
    layout/scroll.cpp
    layout/overlays.cpp
    layout/qt_font_faces.cpp
    layout/qt_text_measurer.cpp
    layout/shrink_fit.cpp
    layout/slide_grouper.cpp
    layout/song_key.cpp
    layout/text_measurer.cpp
    layout/word_wrap.cpp

    freeform/background_copy.cpp
    freeform/builds.cpp
    freeform/compile.cpp
    freeform/doc_cues.cpp
    freeform/doc_edit.cpp
    freeform/doc_linked.cpp
    freeform/doc_objects.cpp
    freeform/doc_paste.cpp
    freeform/doc_slides.cpp
    freeform/document.cpp
    freeform/editor.cpp
    freeform/editor_cues.cpp
    freeform/editor_objects.cpp
    freeform/editor_properties.cpp
    freeform/limits.cpp
    freeform/object_properties.cpp
    freeform/own_media.cpp
    freeform/paint.cpp
    freeform/tokens.cpp

    theme/body_fields.cpp
    theme/conditions.cpp
    theme/element_editor.cpp
    theme/element_properties.cpp
    theme/resolved_theme.cpp
    theme/show_values.cpp
    theme/song_theme_pack.cpp
    theme/theme_elements.cpp
    theme/theme_kind.cpp
    theme/theme_library.cpp
    theme/theme_picks.cpp
    theme/theme_resolver.cpp

    db/bible_lookup.cpp
    db/bible_repository.cpp
    db/config_repository.cpp
    db/database.cpp
    db/folder_tree.cpp
    db/foldered_rows.cpp
    db/font_repository.cpp
    db/freeform_documents.cpp
    db/freeform_repository.cpp
    db/list_order.cpp
    db/media_kind.cpp
    db/media_listing.cpp
    db/media_repository.cpp
    db/record_uids.cpp
    db/schema.cpp
    db/search_text.cpp
    db/service_repository.cpp
    db/signage_repository.cpp
    db/song_repository.cpp
    db/state_tables.cpp
    db/style_profile_repository.cpp
    db/style_profiles.cpp
    db/sync_bookkeeping.cpp
    db/sync_columns.cpp
    db/sync_outbox.cpp
    db/sync_records.cpp
    db/timer_names.cpp
    db/timer_repository.cpp
    db/web_page_repository.cpp

    build/bible_layout.cpp
    build/even_wrap.cpp
    build/sections.cpp
    build/slide_builder.cpp
    build/song_layout.cpp
    build/song_sheet.cpp
    build/title_slides.cpp

    sync/admin_key.cpp
    sync/capture.cpp
    sync/change_file.cpp
    sync/change_notes.cpp
    sync/copies.cpp
    sync/envelope.cpp
    sync/file_bytes.cpp
    sync/file_changes.cpp
    sync/folder_store.cpp
    sync/gate.cpp
    sync/housekeeping.cpp
    sync/library_media.cpp
    sync/library_state.cpp
    sync/letting_go.cpp
    sync/media_json.cpp
    sync/media_pieces.cpp
    sync/member_entries.cpp
    sync/member_list.cpp
    sync/projection.cpp
    sync/projection_writer.cpp
    sync/record_json.cpp
    sync/replicated_state.cpp
    sync/rows.cpp
    sync/shared_log.cpp
    sync/signed_body.cpp
    sync/signed_file.cpp
    sync/snapshot.cpp
    sync/snapshot_file.cpp
    sync/snapshot_state.cpp
    sync/state_rules.cpp
    sync/state_storage.cpp
    sync/store_labels.cpp
    sync/sync_start.cpp
    sync/sync_engine.cpp
    sync/sync_engine_apply.cpp
    sync/sync_engine_catch_up.cpp
    sync/sync_engine_marks.cpp
    sync/sync_engine_media.cpp
    sync/sync_engine_merge.cpp
    sync/sync_engine_send.cpp
    sync/sync_engine_snapshot.cpp
    sync/sync_pass.cpp

    scene/chrome_text.cpp
    scene/freeform_convert.cpp
    scene/paint_order.cpp
    scene/scene_builder.cpp
    scene/scene_frame.cpp
    scene/text_metrics.cpp
    scene/theme_draft_preview.cpp

    session/advance_clock.cpp
    session/player_controller.cpp
    session/section_play.cpp
    session/session.cpp
    session/stack_runtime.cpp
    session/still_frames.cpp
    session/timer_board.cpp

    signage/copy.cpp
    signage/edition.cpp
    signage/needs.cpp
    signage/pairing.cpp
    signage/plan.cpp
    signage/program.cpp
    signage/runner.cpp
    signage/schedule.cpp
    signage/send.cpp
)

add_library(SeventhSlide::core ALIAS seventhslide_core)

# The version lives once, in the project() call, with a beta's label
# (SEVENTHSLIDE_VERSION, the top-level CMakeLists.txt).
configure_file(version.hpp.in
               ${CMAKE_CURRENT_BINARY_DIR}/include/seventhslide/version.hpp @ONLY)

target_include_directories(seventhslide_core PUBLIC include "${CMAKE_CURRENT_BINARY_DIR}/include")

target_link_libraries(seventhslide_core
    PUBLIC
        nlohmann_json::nlohmann_json
        Qt6::Core
        Qt6::Gui
        Qt6::Sql
)
target_link_libraries(seventhslide_core PRIVATE seventhslide_warnings pugixml::pugixml OpenSSL::Crypto
                      ${CMAKE_DL_LIBS})
# macOS: the Computer Name (platform/computer_name.cpp).
if(APPLE)
    target_link_libraries(seventhslide_core PRIVATE
        "-framework CoreFoundation" "-framework SystemConfiguration")
endif()
