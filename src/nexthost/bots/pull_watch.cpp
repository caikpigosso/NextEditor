#include "nexthost/bots/pull_watch.h"
#include "agent/claude_link.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <utility>

namespace next {
namespace {

// As PullChecks in src/pulls/forge.h writes them.
constexpr int kGreen = 2, kRed = 3;
constexpr size_t kLongestPart = 200;

/// It can be a name, and never words.
bool IsPlain(const std::string& text) {
    return !text.empty() && text.size() <= kLongestPart && std::ranges::all_of(text, [](unsigned char letter) { return std::isalnum(letter) || letter == '-' || letter == '_' || letter == '.' || letter == '/' || letter == ':'; });
}

} // namespace

std::vector<PullNews> PullWatch::Look() {
    std::error_code problem;
    const auto time = std::filesystem::last_write_time(m_list, problem);
    if (problem || time == m_time) return {};
    const Json list = Json::parse(ReadFile(m_list), nullptr, false);
    const Json &pulls = PartOf(list, "pulls"), &asked = PartOf(list, "read");
    if (!pulls.is_array() || !asked.is_array()) return {}; // it is written now, or by an editor of before
    m_time = time;
    m_green.clear();
    std::map<std::string, std::map<std::string, Seen>> now;
    for (const Json& each : asked)
        if (each.is_string()) now[each.get<std::string>()];
    std::vector<PullNews> news;
    for (const Json& pull : pulls) {
        const Json& place = PartOf(pull, "repository");
        const std::string repository = TextOf(place, "host") + "/" + TextOf(place, "path"), commit = TextOf(pull, "commit"), branch = TextOf(pull, "branch");
        const auto read = now.find(repository);
        if (read == now.end() || !IsPlain(repository) || !IsPlain(commit)) continue;
        const std::string key = repository + "#" + std::to_string(static_cast<int>(NumberOf(pull, "number")));
        const int checks = static_cast<int>(NumberOf(pull, "checks"));
        const Seen seen{commit, checks == kRed, FlagOf(pull, "isRefused")};
        read->second[key] = seen;
        if (checks == kGreen) m_green.insert(key);
        const auto known = m_known.find(repository);
        if (known == m_known.end()) continue;
        const auto before = known->second.find(key);
        const bool isNew = before == known->second.end(), isMine = FlagOf(pull, "isMine");
        const auto add = [&](PullMoment what) { news.push_back({what, repository, key, commit, IsPlain(branch) ? branch : ""}); };
        if (isMine && seen.isRed && (isNew || !before->second.isRed || before->second.commit != commit)) add(PullMoment::Checks);
        if (isMine && seen.isRefused && (isNew || !before->second.isRefused)) add(PullMoment::Changes);
        if (!isMine && isNew) add(PullMoment::New);
    }
    // One whose server did not answer this time is as it was.
    for (const Json& each : PartOf(list, "unread"))
        if (const auto known = each.is_string() ? m_known.find(each.get<std::string>()) : m_known.end(); known != m_known.end()) now.insert(*known);
    m_known = std::move(now);
    return news;
}

} // namespace next
