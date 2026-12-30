#include "my_list.hpp"

#include <algorithm>

#include "saved.hpp"

namespace pp {

bool MyList::has(const std::string &id) const {
    return std::any_of(titles_.begin(), titles_.end(), [&](const MediaSummary &t) { return t.id == id; });
}

void MyList::toggle(const MediaSummary &title) {
    const auto known = std::find_if(titles_.begin(), titles_.end(), [&](const MediaSummary &t) { return t.id == title.id; });
    if (known != titles_.end()) {
        titles_.erase(known);
        return;
    }
    titles_.insert(titles_.begin(), title);
    if (titles_.size() > maxTitles) titles_.resize(maxTitles);
}

bool MyList::update(const MediaSummary &title) {
    for (auto &t : titles_)
        if (t.id == title.id) {
            if (saved::toJson(t) == saved::toJson(title)) return false;
            t = title;
            return true;
        }
    return false;
}

MyList MyList::load(const std::string &path) {
    MyList out;
    const auto json = saved::read(path);
    if (!json.is_object()) return out;
    if (const auto titles = json.find("titles"); titles != json.end() && titles->is_array())
        for (const auto &item : *titles)
            if (auto title = saved::summary(item); title && out.titles_.size() < maxTitles && !out.has(title->id))
                out.titles_.push_back(std::move(*title));
    return out;
}

bool MyList::save(const std::string &path) const {
    auto titles = saved::Json::array();
    for (const auto &t : titles_) titles.push_back(saved::toJson(t));
    return saved::write(path, {{"titles", std::move(titles)}});
}

} // namespace pp
