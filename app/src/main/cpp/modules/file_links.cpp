#include "dmcresource/file_links.h"

#include <algorithm>
#include <map>
#include <mutex>

#include "dmcresource/resource_session.h"
#include "dmcresource/spider/about.h"

namespace dmcresource::file_links {
namespace {

std::mutex g_mutex;
std::shared_ptr<const FileGroup> g_group;
int g_file = -1;

std::string short_title(const ChildResource& child) {
    const auto full = child_title_in_words(child);
    const auto last = full.rfind(" \xC2\xB7 ");
    return last == std::string::npos ? full : full.substr(0, last);
}

std::vector<Related> related_to(const FileGroup& group, int file) {
    std::vector<Related> out;
    for (const auto& link : group.links) {
        const bool owns = link.owner == file;
        if (!owns && link.part != file) continue;
        const int other = owns ? link.part : link.owner;
        out.push_back({other, child_title_in_words(group.files[static_cast<std::size_t>(other)]), owns ? link.part_is : link.owner_is});
    }
    return out;
}

}  // namespace

void add(std::vector<FileLink>& links, int owner, int part, const char* part_is, const char* owner_is) {
    if (owner < 0 || part < 0 || owner == part) return;
    const bool known = std::ranges::any_of(links, [&](const FileLink& l) { return l.owner == owner && l.part == part && std::string_view{l.part_is} == part_is; });
    if (!known) links.push_back({owner, part, part_is, owner_is});
}

void complete(Session* archive) {
    if (archive == nullptr) return;
    int textures = -1, sets = 0, bank = -1, banks = 0, head = -1, heads = 0;
    std::vector<int> geometry;
    for (int i = 0; i < static_cast<int>(archive->children.size()); ++i) {
        switch (archive->children[static_cast<std::size_t>(i)].probe.format) {
            case Format::Ptx: textures = i, ++sets; break;
            case Format::Scm: geometry.push_back(i); break;
            case Format::Vag: bank = i, ++banks; break;
            case Format::SoundHeader: head = i, ++heads; break;
            default: break;
        }
    }
    if (sets == 1)
        for (const int g : geometry) add(archive->links, g, textures, "its textures", "wears these textures");
    if (banks == 1 && heads == 1) add(archive->links, bank, head, "the settings of these sounds", "the sounds these settings are for");
}

void join(const Session& parent, int index, Session* child) {
    if (child == nullptr) return;
    auto& kept = parent.link_group;
    auto& places = parent.link_places;
    if (kept == nullptr) {
        if (parent.links.empty()) return;
        auto group = std::make_shared<FileGroup>();
        const auto place = [&](int i) {
            const auto [at, fresh] = places.try_emplace(i, static_cast<int>(group->files.size()));
            if (fresh) group->files.push_back(parent.children[static_cast<std::size_t>(i)]);
            return at->second;
        };
        for (const auto& link : parent.links) {
            if (std::max(link.owner, link.part) >= static_cast<int>(parent.children.size())) continue;
            const int owner = place(link.owner);
            group->links.push_back({owner, place(link.part), link.part_is, link.owner_is});
        }
        kept = std::move(group);
    }
    const auto at = places.find(index);
    if (at == places.end()) return;
    child->group = kept;
    child->group_file = at->second;
}

std::vector<Related> related(const Session* session) {
    if (session == nullptr || session->group == nullptr || session->group_file < 0) return {};
    return related_to(*session->group, session->group_file);
}

std::string archive_text(const Session* archive) {
    if (archive == nullptr || archive->links.empty()) return {};
    std::map<int, std::string> owners;
    for (const auto& link : archive->links) {
        if (std::max(link.owner, link.part) >= static_cast<int>(archive->children.size())) continue;
        owners[link.owner] += "    " + short_title(archive->children[static_cast<std::size_t>(link.part)]) + ": " + link.part_is + "\n";
    }
    std::string out;
    for (const auto& [owner, parts] : owners) out += "- " + short_title(archive->children[static_cast<std::size_t>(owner)]) + "\n" + parts;
    return out;
}

void hold(const Session& session) {
    const std::lock_guard lock{g_mutex};
    g_group = session.group;
    g_file = session.group_file;
}

Card card() {
    const std::lock_guard lock{g_mutex};
    if (g_group == nullptr || g_file < 0) return {};
    Card out{"Belongs with " + short_title(g_group->files[static_cast<std::size_t>(g_file)]), {}};
    for (const auto& r : related_to(*g_group, g_file)) {
        const auto name = short_title(g_group->files[static_cast<std::size_t>(r.file)]);
        const auto same = std::ranges::find(out.files, r.file, &std::pair<int, std::string>::first);
        if (same == out.files.end()) out.files.emplace_back(r.file, name + ": " + r.words);
        else same->second += ", " + r.words;
    }
    return out;
}

std::unique_ptr<Session> open(int file, std::string* title) {
    std::shared_ptr<const FileGroup> group;
    {
        const std::lock_guard lock{g_mutex};
        group = g_group;
    }
    if (group == nullptr || file < 0 || static_cast<std::size_t>(file) >= group->files.size()) return nullptr;
    const auto& child = group->files[static_cast<std::size_t>(file)];
    auto session = session_from_child(child);
    if (session == nullptr) return nullptr;
    session->group = group;
    session->group_file = file;
    if (title != nullptr) *title = child_title_in_words(child);
    return session;
}

}  // namespace dmcresource::file_links
