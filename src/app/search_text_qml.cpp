#include "search_text_qml.hpp"

#include <seventhslide/db/search_text.hpp>

namespace seventhslide::app {

bool SearchText::matches(const QString& text, const QString& query) const
{
    return db::SearchQuery(query).matches(text);
}

int SearchText::compareNames(const QString& a, const QString& b) const
{
    return db::name_collator().compare(a, b);
}

} // namespace seventhslide::app
