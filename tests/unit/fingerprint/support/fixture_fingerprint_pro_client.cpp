#include "fixture_fingerprint_pro_client.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

#include "url_shortener/commands/json_scan.hpp"

namespace url_shortener
{
namespace fingerprint
{
namespace testing
{

FixtureFingerprintProClient::FixtureFingerprintProClient(
    std::string fixtures_dir)
    : m_fixtures_dir(std::move(fixtures_dir))
{
}

bool FixtureFingerprintProClient::verify(const std::string& request_id,
                                         FingerprintProVerification* out,
                                         std::string* error)
{
    if (out == nullptr) {
        if (error != nullptr) {
            *error = "null_output";
        }
        return false;
    }
    *out = FingerprintProVerification {};

    const std::string path =
        m_fixtures_dir + "/pro_verification_" + request_id + ".json";
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error != nullptr) {
            *error = "fixture_not_found";
        }
        return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();

    commands::scan_result scan = commands::scan_object(text);
    if (!scan.ok) {
        if (error != nullptr) {
            *error = "fixture_malformed";
        }
        return false;
    }

    const commands::json_member* verified =
        commands::find_member(scan.members, "verified");
    if (verified != nullptr
        && verified->kind == commands::json_kind::boolean)
    {
        out->verified = verified->raw == "true";
    }
    const commands::json_member* visitor =
        commands::find_member(scan.members, "visitor_id");
    if (visitor != nullptr && visitor->kind == commands::json_kind::string) {
        if (auto decoded = commands::decode_json_string(visitor->raw)) {
            out->visitor_id = *decoded;
        }
    }
    const commands::json_member* req =
        commands::find_member(scan.members, "request_id");
    if (req != nullptr && req->kind == commands::json_kind::string) {
        if (auto decoded = commands::decode_json_string(req->raw)) {
            out->request_id = *decoded;
        }
    }
    const commands::json_member* conf =
        commands::find_member(scan.members, "confidence");
    if (conf != nullptr && conf->kind == commands::json_kind::number) {
        out->confidence = std::strtod(conf->raw.c_str(), nullptr);
    }
    return true;
}

}  // namespace testing
}  // namespace fingerprint
}  // namespace url_shortener
