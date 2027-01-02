#pragma once
#include "nexthost/bots/bot.h"
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace next {

/// Something that happened to a pull request, or to a merge request of GitLab.
struct PullNews {
    PullMoment what = PullMoment::New;
    /// "github.com/owner/name", and with its number.
    std::string repository;
    std::string key;
    std::string commit;
    /// Of the person, and only when a name of a branch is all that it can be read as.
    std::string branch;
};

/// What the window that asks the servers wrote down, compared with what it wrote before. Nothing that somebody else wrote, such as a
/// title, comes out of here. See docs/specs/bots.md.
class PullWatch {
public:
    void Open(std::filesystem::path list) { m_list = std::move(list); }
    /// What is new since the last look. The first look only learns how things are.
    std::vector<PullNews> Look();
    /// The next look is a first one.
    void Forget() { m_known.clear(), m_time = {}; }
    /// The checks of these passed in the last look.
    const std::set<std::string>& Green() const { return m_green; }

private:
    struct Seen {
        std::string commit;
        bool isRed = false, isRefused = false;
    };
    std::filesystem::path m_list;
    std::filesystem::file_time_type m_time;
    /// By repository and key. One that is not here was never read.
    std::map<std::string, std::map<std::string, Seen>> m_known;
    std::set<std::string> m_green;
};

} // namespace next
