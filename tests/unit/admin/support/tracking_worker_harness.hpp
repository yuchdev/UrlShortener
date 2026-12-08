#pragma once

// Shared, header-only harness for the Task 06.0 tracking-worker unit tests
// (admin__40, admin__43). Provides a minimal in-test ILinkStore and helpers to
// build provider payloads + ingest items, so each test wires the worker over
// the in-memory identity repositories without a database.

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <url_shortener/app/link_command_service.hpp>
#include <url_shortener/core/types.hpp>
#include <url_shortener/tracking/tracking_item.hpp>

namespace url_shortener
{
namespace tracking_test
{

/// @brief A minimal in-memory ILinkStore for the worker tests: only the reads
/// the worker uses (findBySlug) are meaningful; the mutators are no-ops.
class FakeLinkStore final : public app::ILinkStore
{
public:
    /// @brief Registers a live (enabled, not deleted) link for @p slug.
    void addLive(const std::string& slug, const std::string& id)
    {
        Link link;
        link.id = id;
        link.slug = slug;
        link.target_url = "https://example.com/target";
        link.enabled = true;
        m_links_[slug] = link;
    }

    /// @brief Registers a disabled link for @p slug (worker must drop it).
    void addDisabled(const std::string& slug, const std::string& id)
    {
        Link link;
        link.id = id;
        link.slug = slug;
        link.target_url = "https://example.com/target";
        link.enabled = false;
        m_links_[slug] = link;
    }

    /// @brief Registers a soft-deleted link for @p slug (worker must drop it).
    void addDeleted(const std::string& slug, const std::string& id)
    {
        Link link;
        link.id = id;
        link.slug = slug;
        link.target_url = "https://example.com/target";
        link.enabled = true;
        link.deleted_at = "2020-01-01T00:00:00Z";
        m_links_[slug] = link;
    }

    std::optional<Link> findBySlug(const std::string& slug) const override
    {
        const auto it = m_links_.find(slug);
        if (it == m_links_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    std::optional<Link> findById(const std::string&) const override
    {
        return std::nullopt;
    }

    bool create(const Link&, app::AppError*) override { return true; }
    bool slugExists(const std::string& slug) const override
    {
        return m_links_.count(slug) != 0;
    }
    void invalidateCache(const std::string&) override {}
    bool update(const Link&, app::AppError*) override { return true; }

private:
    std::map<std::string, Link> m_links_;
};

/// @brief Builds a thumbmark-style provider payload carrying raw visitor /
/// fingerprint ids plus optional extra JSON members (signals, a client `*_hash`
/// the worker must ignore, etc.).
inline std::string makePayload(const std::string& visitor_id,
                               const std::string& fingerprint,
                               const std::string& extra_members = "")
{
    std::string json = "{";
    json += "\"visitor_id\":\"" + visitor_id + "\",";
    json += "\"fingerprint\":\"" + fingerprint + "\",";
    json += "\"confidence\":0.4";
    if (!extra_members.empty()) {
        json += "," + extra_members;
    }
    json += "}";
    return json;
}

/// @brief Builds a tracking ingest item for the worker's input.
inline tracking::TrackingIngestItem makeItem(const std::string& slug,
                                             const std::string& provider,
                                             const std::string& payload,
                                             const std::string& peer_ip,
                                             const std::string& referrer = "")
{
    tracking::TrackingIngestItem item;
    item.kind = tracking::TrackingItemKind::fingerprint;
    item.slug = slug;
    item.provider = provider;
    item.raw_payload = payload;
    item.peer_ip = peer_ip;
    item.referrer = referrer;
    return item;
}

}  // namespace tracking_test
}  // namespace url_shortener
