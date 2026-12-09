// Telim — info/ + statistics/ parsing + list helpers implementation.
// Fresh code; behaviour reference only (see profile.h).

#include "data/profile.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace telim::profile {

namespace {

int64_t fInt(const Json &o, const char *key, int64_t fallback = 0) {
    const Json *v = o.find(key);
    return v ? v->asInt(fallback) : fallback;
}

std::string fStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}

bool fBool(const Json &o, const char *key, bool fallback = false) {
    const Json *v = o.find(key);
    return v ? v->asBool(fallback) : fallback;
}

// formattedText -> plain text (entities dropped; the profile rows show
// plain text).
std::string plainText(const Json *formatted) {
    if (!formatted) return "";
    return fStr(*formatted, "text");
}

std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

bool ciContains(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    return lowerAscii(hay).find(lowerAscii(needle)) != std::string::npos;
}

// "YYYY-MM-DD" from a birthdate object {day, month, year}.
std::string birthdateStr(const Json *bd) {
    if (!bd) return "";
    int64_t d = fInt(*bd, "day"), m = fInt(*bd, "month"), y = fInt(*bd, "year");
    if (d == 0 || m == 0 || y == 0) return "";
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lld", (long long)y,
                  (long long)m, (long long)d);
    return buf;
}

// Opening-hours summary from a businessOpeningHours object: the first
// interval's clock range + timezone. The full per-day editor is the
// Business screen's job, not the profile row's.
std::string openingHoursSummary(const Json *hours) {
    if (!hours) return "";
    const Json *intervals = hours->find("opening_hours");
    if (!intervals || !intervals->isArray() || intervals->arr.empty())
        return "";
    const Json &first = intervals->arr[0];
    int64_t start = fInt(first, "start_minute"), end = fInt(first, "end_minute");
    char buf[96];
    std::string tz = fStr(*hours, "time_zone_id");
    if (tz.empty())
        std::snprintf(buf, sizeof buf, "%02lld:%02lld–%02lld:%02lld",
                      (long long)(start / 60), (long long)(start % 60),
                      (long long)(end / 60), (long long)(end % 60));
    else
        std::snprintf(buf, sizeof buf, "%02lld:%02lld–%02lld:%02lld (%s)",
                      (long long)(start / 60), (long long)(start % 60),
                      (long long)(end / 60), (long long)(end % 60),
                      tz.c_str());
    return buf;
}

}  // namespace

// ---------------------------------------------------------------- full info
data::PeerFull peerFullFromUserFullInfo(int64_t userId, const Json &fullInfo) {
    data::PeerFull out;
    out.peerId = userId;
    out.bio = plainText(fullInfo.find("bio"));
    const Json *phone = fullInfo.find("phone_number");
    out.phone = phone ? phone->asString() : "";
    out.phoneHidden = out.phone.empty();
    const Json *usernames = fullInfo.find("usernames");
    if (usernames) {
        const Json *active = usernames->find("active_usernames");
        if (active && active->isArray())
            for (const Json &u : active->arr)
                out.usernames.push_back(u.asString());
    }
    if (!out.usernames.empty()) out.link = "t.me/" + out.usernames[0];
    out.birthday = birthdateStr(fullInfo.find("birthdate"));
    out.personalChatId = fInt(fullInfo, "personal_chat_id");
    out.giftCount = fInt(fullInfo, "gift_count");
    out.groupInCommonCount = fInt(fullInfo, "group_in_common_count");
    const Json *mainTab = fullInfo.find("main_profile_tab");
    out.mainProfileTab = mainTab ? mainTab->tdType() : "";
    const Json *biz = fullInfo.find("business_info");
    if (biz && biz->isObject()) {
        out.hasBusinessInfo = true;
        const Json *loc = biz->find("location");
        if (loc) out.businessLocation = fStr(*loc, "address");
        out.businessHours = openingHoursSummary(biz->find("opening_hours"));
    }
    return out;
}

data::PeerFull peerFullFromSupergroupFullInfo(int64_t chatId,
                                              const Json &fullInfo) {
    data::PeerFull out;
    out.peerId = chatId;
    out.bio = plainText(fullInfo.find("description"));
    out.memberCount = fInt(fullInfo, "member_count");
    out.adminCount = fInt(fullInfo, "administrator_count");
    out.giftCount = fInt(fullInfo, "gift_count");
    out.canSendGift = fBool(fullInfo, "can_send_gift");
    out.canGetStatistics = fBool(fullInfo, "can_get_statistics");
    out.canGetRevenueStatistics = fBool(fullInfo, "can_get_revenue_statistics");
    const Json *mainTab = fullInfo.find("main_profile_tab");
    out.mainProfileTab = mainTab ? mainTab->tdType() : "";
    out.isCommunity = fInt(fullInfo, "community_id") != 0;
    out.linkedChatId = fInt(fullInfo, "linked_chat_id");
    out.directMessagesChatId = fInt(fullInfo, "direct_messages_chat_id");
    const Json *loc = fullInfo.find("location");
    if (loc) out.location = fStr(*loc, "address");
    return out;
}

data::PeerFull peerFullFromBasicGroupFullInfo(int64_t chatId,
                                              const Json &fullInfo) {
    data::PeerFull out;
    out.peerId = chatId;
    out.bio = plainText(fullInfo.find("description"));
    // basicGroupFullInfo has NO member_count field (td_api.tl:3492) —
    // the member count is the members array's size.
    const Json *members = fullInfo.find("members");
    out.memberCount =
        (members && members->isArray()) ? (int64_t)members->arr.size() : 0;
    return out;
}

// ---------------------------------------------------------------- members
data::Member::Role roleFromMemberStatus(const Json &status) {
    std::string t = status.tdType();
    if (t == "chatMemberStatusCreator") return data::Member::Role::Owner;
    if (t == "chatMemberStatusAdministrator") return data::Member::Role::Admin;
    return data::Member::Role::Member;
}

data::Member memberFromChatMember(const Json &chatMember,
                                  const data::Session &session) {
    data::Member out;
    const Json *memberId = chatMember.find("member_id");
    if (memberId) {
        const Json *uid = memberId->find("user_id");
        if (uid) out.userId = uid->asInt();
    }
    if (const data::Peer *p = session.peer(out.userId)) {
        out.name = p->name;
        out.status = p->status;
        out.isBot = p->isBot;
    }
    const Json *status = chatMember.find("status");
    if (status) {
        out.role = roleFromMemberStatus(*status);
        out.customRank = fStr(*status, "custom_title");
        // chatMember.tag is the member's custom tag (td_api.tl:3292);
        // it doubles as the rank text when no admin custom title
        // exists. Kick/tag gates need the viewer's own status, which
        // the caller knows — canRemove/canEditTag are filled by the
        // caller, not here.
        if (out.customRank.empty()) out.customRank = fStr(chatMember, "tag");
        out.canRemove = false;
        out.canEditTag = out.role != data::Member::Role::Owner;
    }
    return out;
}

std::vector<data::Member> inlineMembers(
    const std::vector<data::Member> &members) {
    std::vector<data::Member> out;
    for (size_t i = 0; i < members.size() && (int)i < kMembersInlineMax; i++)
        out.push_back(members[i]);
    return out;
}

bool membersNeedSearch(int64_t totalCount) {
    return totalCount >= kEnableSearchMembersAfterCount;
}

std::vector<data::Member> filterMembers(
    const std::vector<data::Member> &members, const std::string &query) {
    if (query.empty()) return members;
    std::vector<data::Member> out;
    for (const data::Member &m : members)
        if (ciContains(m.name, query)) out.push_back(m);
    return out;
}

// ---------------------------------------------------------------- statistics
bool parseStatisticalGraph(const Json &graph, const std::string &title,
                           data::StatChart &out) {
    out = data::StatChart{};
    out.title = title;
    // statisticalGraphData { json_data, zoom_token } (td_api.tl:11410).
    const Json *token = graph.find("zoom_token");
    out.zoomToken = token ? token->asString() : "";
    const Json *jsonText = graph.find("json_data");
    if (!jsonText) jsonText = graph.find("json");  // older payloads
    if (!jsonText) return false;
    Json parsed;
    if (!jsonParse(jsonText->asString(), parsed)) return false;
    const Json *x = parsed.find("x");
    if (x && x->isArray())
        for (const Json &v : x->arr) out.x.push_back(v.asInt());
    // Lines: the payload is an array of {name, y:[...]} in the
    // "columns" form used by the server; tdesktop's parser reads the
    // same field names. Accept both "columns" and "lines".
    const Json *cols = parsed.find("columns");
    if (!cols) cols = parsed.find("lines");
    if (cols && cols->isArray()) {
        for (const Json &col : cols->arr) {
            const Json *name = col.find("name");
            out.lineNames.push_back(name ? name->asString() : "");
            std::vector<int64_t> vals;
            const Json *y = col.find("y");
            if (y && y->isArray())
                for (const Json &v : y->arr) vals.push_back(v.asInt());
            out.lineValues.push_back(std::move(vals));
        }
    }
    // Single-line payloads carry a bare "y" array at the top level.
    if (out.lineValues.empty()) {
        const Json *y = parsed.find("y");
        if (y && y->isArray()) {
            std::vector<int64_t> vals;
            for (const Json &v : y->arr) vals.push_back(v.asInt());
            out.lineValues.push_back(std::move(vals));
            out.lineNames.push_back(title);
        }
    }
    const Json *sub = parsed.find("subchart");
    if (sub && sub->isObject()) {
        out.hasSubchart = fBool(*sub, "show", false);
        const Json *dz = sub->find("defaultZoom");
        if (dz && dz->isArray() && dz->arr.size() >= 2) {
            out.defaultZoomFrom = dz->arr[0].asInt() / 1000.0;
            out.defaultZoomTo = dz->arr[1].asInt() / 1000.0;
        }
    }
    out.kind = out.lineValues.size() > 1 ? "double-line" : "line";
    return !out.lineValues.empty();
}

data::ChatStatistics statisticsFromChatStatistics(
    const Json &stats, const std::vector<std::string> &graphTitles) {
    // chatStatisticsChannel / chatStatisticsSupergroup (td_api.tl
    // 11473 / 11498): named statisticalValue fields + named
    // StatisticalGraph fields — NOT an overview/graphs array. The
    // graphTitles are supplied by the caller in the note's order
    // (channel: 12 charts; group: 8 charts).
    data::ChatStatistics out;
    out.loaded = true;
    auto addTile = [&](const char *name, const char *field) {
        const Json *v = stats.find(field);
        if (!v || !v->isObject()) return;
        const Json *val = v->find("value");
        data::StatOverviewTile t;
        t.name = name;
        t.value = val ? (int64_t)val->asInt() : 0;
        const Json *prev = v->find("previous_value");
        t.previous = prev ? (int64_t)prev->asInt() : 0;
        out.overview.push_back(t);
    };
    auto addGraph = [&](const char *field, const std::string &title) {
        const Json *g = stats.find(field);
        if (!g) return;
        data::StatChart chart;
        if (parseStatisticalGraph(*g, title, chart))
            out.charts.push_back(std::move(chart));
    };
    std::string type = stats.tdType();
    if (type == "chatStatisticsChannel") {
        addTile("Members", "member_count");
        addTile("Mean views", "mean_message_view_count");
        addTile("Mean shares", "mean_message_share_count");
        addTile("Mean reactions", "mean_message_reaction_count");
        addTile("Mean story views", "mean_story_view_count");
        addTile("Mean story shares", "mean_story_share_count");
        addTile("Mean story reactions", "mean_story_reaction_count");
        const char *fields[12] = {
            "member_count_graph", "join_graph", "mute_graph",
            "view_count_by_hour_graph", "view_count_by_source_graph",
            "join_by_source_graph", "language_graph",
            "message_interaction_graph", "message_reaction_graph",
            "story_interaction_graph", "story_reaction_graph",
            "instant_view_interaction_graph"};
        for (size_t i = 0; i < 12; i++)
            addGraph(fields[i], i < graphTitles.size() ? graphTitles[i] : "");
        const Json *recent = stats.find("recent_interactions");
        if (recent && recent->isArray()) {
            for (const Json &ri : recent->arr) {
                data::StatRecentPost p;
                const Json *ot = ri.find("object_type");
                if (ot) {
                    const Json *mid = ot->find("message_id");
                    if (mid) p.messageId = mid->asInt();
                }
                p.views = fInt(ri, "view_count");
                p.forwards = fInt(ri, "forward_count");
                p.reactions = fInt(ri, "reaction_count");
                out.recentPosts.push_back(p);
            }
        }
    } else {
        // chatStatisticsSupergroup (and anything else shaped like it).
        addTile("Members", "member_count");
        addTile("Messages", "message_count");
        addTile("Viewers", "viewer_count");
        addTile("Senders", "sender_count");
        const char *fields[8] = {"member_count_graph", "join_graph",
                                 "join_by_source_graph", "language_graph",
                                 "message_content_graph", "action_graph",
                                 "day_graph", "week_graph"};
        for (size_t i = 0; i < 8; i++)
            addGraph(fields[i], i < graphTitles.size() ? graphTitles[i] : "");
        // Ranked lists: top_senders / top_administrators / top_inviters.
        const Json *senders = stats.find("top_senders");
        if (senders && senders->isArray()) {
            std::vector<data::StatRankedRow> rows;
            for (const Json &s : senders->arr) {
                data::StatRankedRow r;
                r.peerId = fInt(s, "user_id");
                r.messages = fInt(s, "sent_message_count");
                r.characters = fInt(s, "average_character_count");
                rows.push_back(r);
            }
            if (!rows.empty()) out.ranked.push_back({"Members", rows});
        }
        const Json *admins = stats.find("top_administrators");
        if (admins && admins->isArray()) {
            std::vector<data::StatRankedRow> rows;
            for (const Json &a : admins->arr) {
                data::StatRankedRow r;
                r.peerId = fInt(a, "user_id");
                r.deletions = fInt(a, "deleted_message_count");
                r.bans = fInt(a, "banned_user_count");
                r.restrictions = fInt(a, "restricted_user_count");
                rows.push_back(r);
            }
            if (!rows.empty()) out.ranked.push_back({"Admins", rows});
        }
        const Json *inviters = stats.find("top_inviters");
        if (inviters && inviters->isArray()) {
            std::vector<data::StatRankedRow> rows;
            for (const Json &iv : inviters->arr) {
                data::StatRankedRow r;
                r.peerId = fInt(iv, "user_id");
                r.invitations = fInt(iv, "added_member_count");
                rows.push_back(r);
            }
            if (!rows.empty()) out.ranked.push_back({"Inviters", rows});
        }
    }
    const Json *period = stats.find("period");
    if (period) {
        int64_t start = fInt(*period, "start_date");
        int64_t end = fInt(*period, "end_date");
        if (start != 0 && end != 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%lld – %lld", (long long)start,
                          (long long)end);
            out.period = buf;
        }
    }
    return out;
}

data::ChatStatistics statisticsFromMessageStatistics(const Json &stats) {
    // messageStatistics (td_api.tl:11519): two named graphs.
    data::ChatStatistics out;
    out.loaded = true;
    const char *fields[2] = {"message_interaction_graph",
                             "message_reaction_graph"};
    const char *titles[2] = {"Interactions", "Reactions by emotion"};
    for (int i = 0; i < 2; i++) {
        const Json *g = stats.find(fields[i]);
        if (!g) continue;
        data::StatChart chart;
        if (parseStatisticalGraph(*g, titles[i], chart))
            out.charts.push_back(std::move(chart));
    }
    return out;
}

// ---------------------------------------------------------------- segment tree
SegmentTree::SegmentTree(const std::vector<int64_t> &values) {
    n_ = (int)values.size();
    if (n_ == 0) return;
    mins_.assign(4 * n_, 0);
    maxs_.assign(4 * n_, 0);
    build(1, 0, n_ - 1, values);
}

void SegmentTree::build(int node, int l, int r,
                        const std::vector<int64_t> &v) {
    if (l == r) {
        mins_[node] = maxs_[node] = v[l];
        return;
    }
    int m = (l + r) / 2;
    build(node * 2, l, m, v);
    build(node * 2 + 1, m + 1, r, v);
    mins_[node] = std::min(mins_[node * 2], mins_[node * 2 + 1]);
    maxs_[node] = std::max(maxs_[node * 2], maxs_[node * 2 + 1]);
}

std::pair<int64_t, int64_t> SegmentTree::rangeMinMax(int lo, int hi) const {
    if (n_ == 0 || lo > hi) return {0, 0};
    lo = std::max(0, lo);
    hi = std::min(n_ - 1, hi);
    if (lo > hi) return {0, 0};
    return query(1, 0, n_ - 1, lo, hi);
}

std::pair<int64_t, int64_t> SegmentTree::query(int node, int l, int r,
                                               int ql, int qr) const {
    if (qr < l || r < ql) return {INT64_MAX, INT64_MIN};
    if (ql <= l && r <= qr) return {mins_[node], maxs_[node]};
    int m = (l + r) / 2;
    auto left = query(node * 2, l, m, ql, qr);
    auto right = query(node * 2 + 1, m + 1, r, ql, qr);
    return {std::min(left.first, right.first),
            std::max(left.second, right.second)};
}

// ---------------------------------------------------------------- misc
data::StoryAlbum storyAlbumFromTl(const Json &album) {
    data::StoryAlbum out;
    out.id = (int32_t)fInt(album, "id");
    out.name = fStr(album, "name");
    return out;
}

data::JoinRequest joinRequestFromTl(const Json &request,
                                    const data::Session &session) {
    data::JoinRequest out;
    out.userId = fInt(request, "user_id");
    out.date = fInt(request, "date");
    out.bio = fStr(request, "bio");
    if (const data::Peer *p = session.peer(out.userId)) out.name = p->name;
    return out;
}

data::SavedTopic savedTopicFromTl(const Json &topic) {
    // savedMessagesTopic { id, type, is_pinned, order, ... }
    // (td_api.tl:4716).
    data::SavedTopic out;
    out.id = fInt(topic, "id");
    const Json *type = topic.find("type");
    if (type) {
        std::string t = type->tdType();
        if (t == "savedMessagesTopicTypeMyNotes") out.title = "My Notes";
        else if (t == "savedMessagesTopicTypeAuthorHidden")
            out.title = "Hidden author";
        else if (t == "savedMessagesTopicTypeSavedFromChat")
            out.title = "Saved from chat";
    }
    if (out.title.empty()) out.title = "Saved topic";
    return out;
}

}  // namespace telim::profile
