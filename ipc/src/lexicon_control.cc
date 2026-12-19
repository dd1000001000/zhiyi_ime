// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/lexicon_control.h>

#include <limits>
#include <utility>

#include <windows.h>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/control_protocol.h>

namespace cxxime {
namespace {

using json = nlohmann::json;

const char* operation_name(LexiconOperation operation) {
    switch (operation) {
        case LexiconOperation::kQuery:
            return "query";
        case LexiconOperation::kAdd:
            return "add";
        case LexiconOperation::kReplace:
            return "replace";
        case LexiconOperation::kDelete:
            return "delete";
        case LexiconOperation::kImport:
            return "import";
        case LexiconOperation::kSave:
            return "save";
        case LexiconOperation::kClear:
            return "clear";
        case LexiconOperation::kQuerySystemEntryStatus:
            return "query_system_entry_status";
        case LexiconOperation::kDisableSystemEntry:
            return "disable_system_entry";
        case LexiconOperation::kRestoreSystemEntry:
            return "restore_system_entry";
        case LexiconOperation::kQueryCandidateOrder:
            return "query_candidate_order";
        case LexiconOperation::kSetCandidateOrder:
            return "set_candidate_order";
        case LexiconOperation::kClearCandidateOrder:
            return "clear_candidate_order";
        case LexiconOperation::kClearProfileStats:
            return "clear_profile_stats";
        default:
            return "unknown";
    }
}

LexiconOperation parse_operation(const std::string& operation) {
    if (operation == "query") {
        return LexiconOperation::kQuery;
    }
    if (operation == "add") {
        return LexiconOperation::kAdd;
    }
    if (operation == "replace") {
        return LexiconOperation::kReplace;
    }
    if (operation == "delete") {
        return LexiconOperation::kDelete;
    }
    if (operation == "import") {
        return LexiconOperation::kImport;
    }
    if (operation == "save") {
        return LexiconOperation::kSave;
    }
    if (operation == "clear") {
        return LexiconOperation::kClear;
    }
    if (operation == "query_system_entry_status") {
        return LexiconOperation::kQuerySystemEntryStatus;
    }
    if (operation == "disable_system_entry") {
        return LexiconOperation::kDisableSystemEntry;
    }
    if (operation == "restore_system_entry") {
        return LexiconOperation::kRestoreSystemEntry;
    }
    if (operation == "query_candidate_order") {
        return LexiconOperation::kQueryCandidateOrder;
    }
    if (operation == "set_candidate_order") {
        return LexiconOperation::kSetCandidateOrder;
    }
    if (operation == "clear_candidate_order") {
        return LexiconOperation::kClearCandidateOrder;
    }
    if (operation == "clear_profile_stats") {
        return LexiconOperation::kClearProfileStats;
    }
    return LexiconOperation::kUnknown;
}

const char* kind_name(UserDictKind kind) { return kind == UserDictKind::WUBI ? "wubi" : "pinyin"; }

bool parse_kind(const std::string& value, UserDictKind* kind) {
    if (!kind) {
        return false;
    }
    if (value == "pinyin") {
        *kind = UserDictKind::PINYIN;
        return true;
    }
    if (value == "wubi") {
        *kind = UserDictKind::WUBI;
        return true;
    }
    return false;
}

const char* resource_name(LexiconResource resource) {
    switch (resource) {
        case LexiconResource::kCandidatePreference:
            return "candidate_preference";
        case LexiconResource::kDisabledSystemLexicon:
            return "disabled_system_lexicon";
        case LexiconResource::kManualCandidateOrder:
            return "manual_candidate_order";
        case LexiconResource::kUserLexicon:
        default:
            return "user_lexicon";
    }
}

bool parse_resource(const std::string& value, LexiconResource* resource) {
    if (!resource) {
        return false;
    }
    if (value == "user_lexicon") {
        *resource = LexiconResource::kUserLexicon;
        return true;
    }
    if (value == "candidate_preference") {
        *resource = LexiconResource::kCandidatePreference;
        return true;
    }
    if (value == "disabled_system_lexicon") {
        *resource = LexiconResource::kDisabledSystemLexicon;
        return true;
    }
    if (value == "manual_candidate_order") {
        *resource = LexiconResource::kManualCandidateOrder;
        return true;
    }
    return false;
}

bool read_size(const json& object, const char* key, std::size_t* value) {
    if (!value || !object.contains(key) || !object[key].is_number_unsigned()) {
        return false;
    }
    const std::uint64_t parsed = object[key].get<std::uint64_t>();
    if (parsed > (std::numeric_limits<std::size_t>::max)()) {
        return false;
    }
    *value = static_cast<std::size_t>(parsed);
    return true;
}

const char* candidate_order_reason_name(CandidateOrderReason reason) {
    switch (reason) {
        case CandidateOrderReason::kManual:
            return "manual";
        case CandidateOrderReason::kLearned:
            return "learned";
        case CandidateOrderReason::kUserLexicon:
            return "user_lexicon";
        case CandidateOrderReason::kDefault:
        default:
            return "default";
    }
}

bool parse_candidate_order_reason(const std::string& value, CandidateOrderReason* reason) {
    if (!reason) {
        return false;
    }
    if (value == "manual") {
        *reason = CandidateOrderReason::kManual;
    } else if (value == "learned") {
        *reason = CandidateOrderReason::kLearned;
    } else if (value == "user_lexicon") {
        *reason = CandidateOrderReason::kUserLexicon;
    } else if (value == "default") {
        *reason = CandidateOrderReason::kDefault;
    } else {
        return false;
    }
    return true;
}

bool dump_json(const json& object, std::string* payload) {
    try {
        *payload = object.dump();
        return true;
    } catch (const json::exception&) {
        payload->clear();
        return false;
    }
}

bool decode_candidate_order_entries(const json& object,
                                    std::vector<ManualCandidateOrderEntry>* entries) {
    if (!entries || !object.is_array() || object.size() > LEXICON_CONTROL_MAX_LIMIT) {
        return false;
    }
    for (const auto& item : object) {
        if (!item.is_object() || !item.contains("text") || !item["text"].is_string() ||
            !item.contains("code") || !item["code"].is_string() ||
            !item.contains("syllables") || !item["syllables"].is_string()) {
            return false;
        }
        entries->push_back({item["text"].get<std::string>(), item["code"].get<std::string>(),
                            item["syllables"].get<std::string>()});
    }
    return true;
}

json encode_candidate_order_entries(const std::vector<ManualCandidateOrderEntry>& entries) {
    json encoded = json::array();
    for (const auto& entry : entries) {
        encoded.push_back({{"text", entry.text},
                           {"code", entry.code},
                           {"syllables", entry.syllables}});
    }
    return encoded;
}

} // namespace

bool encode_lexicon_request(const LexiconControlRequest& request, std::string* payload) {
    if (!payload || request.operation == LexiconOperation::kUnknown) {
        return false;
    }

    json object = {{"operation", operation_name(request.operation)},
                   {"kind", kind_name(request.kind)},
                   {"resource", resource_name(request.resource)}};
    switch (request.operation) {
        case LexiconOperation::kQuery:
            object["query"] = request.query;
            object["exact_text"] = request.exact_text;
            object["offset"] = request.offset;
            object["limit"] = request.limit;
            break;
        case LexiconOperation::kAdd:
            object["text"] = request.text;
            object["code"] = request.code;
            if (!request.syllables.empty()) {
                object["syllables"] = request.syllables;
            }
            break;
        case LexiconOperation::kDelete:
            if (request.entries.empty() || request.entries.size() > LEXICON_CONTROL_MAX_LIMIT) {
                return false;
            }
            object["entries"] = json::array();
            for (const auto& entry : request.entries) {
                object["entries"].push_back({{"text", entry.text}, {"code", entry.code}});
            }
            break;
        case LexiconOperation::kDisableSystemEntry:
        case LexiconOperation::kRestoreSystemEntry:
            object["text"] = request.text;
            break;
        case LexiconOperation::kQuerySystemEntryStatus:
            object["texts"] = request.texts;
            break;
        case LexiconOperation::kReplace:
            object["old_text"] = request.old_text;
            object["old_code"] = request.old_code;
            object["text"] = request.text;
            object["code"] = request.code;
            if (!request.syllables.empty()) {
                object["syllables"] = request.syllables;
            }
            break;
        case LexiconOperation::kImport:
            object["source_path"] = request.source_path;
            break;
        case LexiconOperation::kSave:
        case LexiconOperation::kClear:
        case LexiconOperation::kClearProfileStats:
            break;
        case LexiconOperation::kQueryCandidateOrder:
            object["code"] = request.code;
            object["limit"] = request.limit;
            break;
        case LexiconOperation::kSetCandidateOrder:
            object["code"] = request.code;
            object["expected_version"] = request.expected_version;
            object["entries"] = encode_candidate_order_entries(request.candidate_order);
            break;
        case LexiconOperation::kClearCandidateOrder:
            object["code"] = request.code;
            object["expected_version"] = request.expected_version;
            break;
        default:
            return false;
    }
    return dump_json(object, payload) && payload->size() <= CONTROL_MAX_PAYLOAD;
}

bool decode_lexicon_request(const std::string& payload, LexiconControlRequest* request) {
    if (!request) {
        return false;
    }
    try {
        const json object = json::parse(payload);
        if (!object.is_object() || !object.contains("operation") ||
            !object["operation"].is_string() || !object.contains("kind") ||
            !object["kind"].is_string() || !object.contains("resource") ||
            !object["resource"].is_string()) {
            return false;
        }

        LexiconControlRequest parsed;
        parsed.operation = parse_operation(object["operation"].get<std::string>());
        if (parsed.operation == LexiconOperation::kUnknown ||
            !parse_kind(object["kind"].get<std::string>(), &parsed.kind) ||
            !parse_resource(object["resource"].get<std::string>(), &parsed.resource)) {
            return false;
        }

        switch (parsed.operation) {
            case LexiconOperation::kQuery:
                if (!object.contains("query") || !object["query"].is_string() ||
                    (object.contains("exact_text") && !object["exact_text"].is_boolean()) ||
                    !read_size(object, "offset", &parsed.offset) ||
                    !read_size(object, "limit", &parsed.limit) || parsed.limit == 0 ||
                    parsed.limit > LEXICON_CONTROL_MAX_LIMIT) {
                    return false;
                }
                parsed.query = object["query"].get<std::string>();
                if (object.contains("exact_text")) {
                    parsed.exact_text = object["exact_text"].get<bool>();
                }
                break;
            case LexiconOperation::kAdd:
                if (!object.contains("text") || !object["text"].is_string() ||
                    !object.contains("code") || !object["code"].is_string() ||
                    (object.contains("syllables") && !object["syllables"].is_string())) {
                    return false;
                }
                parsed.text = object["text"].get<std::string>();
                parsed.code = object["code"].get<std::string>();
                if (object.contains("syllables")) {
                    parsed.syllables = object["syllables"].get<std::string>();
                }
                break;
            case LexiconOperation::kDelete:
                if (!object.contains("entries") || !object["entries"].is_array() ||
                    object["entries"].empty() ||
                    object["entries"].size() > LEXICON_CONTROL_MAX_LIMIT) {
                    return false;
                }
                for (const auto& item : object["entries"]) {
                    if (!item.is_object() || !item.contains("text") || !item["text"].is_string() ||
                        !item.contains("code") || !item["code"].is_string()) {
                        return false;
                    }
                    parsed.entries.push_back(
                        {item["text"].get<std::string>(), item["code"].get<std::string>()});
                }
                break;
            case LexiconOperation::kDisableSystemEntry:
            case LexiconOperation::kRestoreSystemEntry:
                if (!object.contains("text") || !object["text"].is_string()) {
                    return false;
                }
                parsed.text = object["text"].get<std::string>();
                break;
            case LexiconOperation::kQuerySystemEntryStatus:
                if (!object.contains("texts") || !object["texts"].is_array() ||
                    object["texts"].empty() ||
                    object["texts"].size() > LEXICON_CONTROL_MAX_LIMIT) {
                    return false;
                }
                for (const auto& text : object["texts"]) {
                    if (!text.is_string() || text.get_ref<const std::string&>().empty()) {
                        return false;
                    }
                    parsed.texts.push_back(text.get<std::string>());
                }
                break;
            case LexiconOperation::kReplace:
                if (!object.contains("old_text") || !object["old_text"].is_string() ||
                    !object.contains("old_code") || !object["old_code"].is_string() ||
                    !object.contains("text") || !object["text"].is_string() ||
                    !object.contains("code") || !object["code"].is_string() ||
                    (object.contains("syllables") && !object["syllables"].is_string())) {
                    return false;
                }
                parsed.old_text = object["old_text"].get<std::string>();
                parsed.old_code = object["old_code"].get<std::string>();
                parsed.text = object["text"].get<std::string>();
                parsed.code = object["code"].get<std::string>();
                if (object.contains("syllables")) {
                    parsed.syllables = object["syllables"].get<std::string>();
                }
                break;
            case LexiconOperation::kImport:
                if (!object.contains("source_path") || !object["source_path"].is_string() ||
                    object["source_path"].get_ref<const std::string&>().empty()) {
                    return false;
                }
                parsed.source_path = object["source_path"].get<std::string>();
                break;
            case LexiconOperation::kSave:
            case LexiconOperation::kClear:
            case LexiconOperation::kClearProfileStats:
                break;
            case LexiconOperation::kQueryCandidateOrder:
                if (!object.contains("code") || !object["code"].is_string() ||
                    !read_size(object, "limit", &parsed.limit) || parsed.limit == 0 ||
                    parsed.limit > LEXICON_CONTROL_MAX_LIMIT) {
                    return false;
                }
                parsed.code = object["code"].get<std::string>();
                break;
            case LexiconOperation::kSetCandidateOrder:
                if (!object.contains("code") || !object["code"].is_string() ||
                    !object.contains("expected_version") ||
                    !object["expected_version"].is_number_unsigned() ||
                    !object.contains("entries") ||
                    !decode_candidate_order_entries(object["entries"], &parsed.candidate_order)) {
                    return false;
                }
                parsed.code = object["code"].get<std::string>();
                parsed.expected_version = object["expected_version"].get<std::uint64_t>();
                break;
            case LexiconOperation::kClearCandidateOrder:
                if (!object.contains("code") || !object["code"].is_string() ||
                    !object.contains("expected_version") ||
                    !object["expected_version"].is_number_unsigned()) {
                    return false;
                }
                parsed.code = object["code"].get<std::string>();
                parsed.expected_version = object["expected_version"].get<std::uint64_t>();
                break;
            default:
                return false;
        }

        *request = std::move(parsed);
        return true;
    } catch (const json::exception&) {
        return false;
    }
}

bool encode_lexicon_result(const LexiconControlResult& result, std::string* payload) {
    if (!payload || result.operation == LexiconOperation::kUnknown) {
        return false;
    }

    json object = {{"operation", operation_name(result.operation)},
                   {"succeeded", result.succeeded},
                   {"error_code", result.error_code}};
    if (result.operation == LexiconOperation::kQuery ||
        result.operation == LexiconOperation::kQuerySystemEntryStatus) {
        object["resource_total"] = result.query.resource_total;
        object["match_total"] = result.query.match_total;
        object["offset"] = result.query.offset;
        object["has_more"] = result.query.has_more;
        object["entries"] = json::array();
        for (const auto& entry : result.query.entries) {
            object["entries"].push_back(
                {{"text", entry.text},
                 {"code", entry.code},
                 {"frequency", entry.frequency},
                 {"sequence", entry.sequence},
                 {"syllables", entry.syllables}});
        }
    } else if (result.operation == LexiconOperation::kQueryCandidateOrder ||
               result.operation == LexiconOperation::kSetCandidateOrder ||
               result.operation == LexiconOperation::kClearCandidateOrder) {
        object["input_code"] = result.candidate_order.input_code;
        object["version"] = result.candidate_order.version;
        object["has_more"] = result.candidate_order.has_more;
        object["manual_entries"] =
            encode_candidate_order_entries(result.candidate_order.manual_entries);
        object["entries"] = json::array();
        for (const auto& entry : result.candidate_order.entries) {
            object["entries"].push_back({{"text", entry.text},
                                         {"code", entry.code},
                                         {"syllables", entry.syllables},
                                         {"reason", candidate_order_reason_name(entry.reason)},
                                         {"available", entry.available}});
        }
    }
    return dump_json(object, payload) && payload->size() <= CONTROL_MAX_PAYLOAD;
}

bool decode_lexicon_result(const std::string& payload, LexiconControlResult* result) {
    if (!result) {
        return false;
    }
    try {
        const json object = json::parse(payload);
        if (!object.is_object() || !object.contains("operation") ||
            !object["operation"].is_string() || !object.contains("succeeded") ||
            !object["succeeded"].is_boolean() || !object.contains("error_code") ||
            !object["error_code"].is_number_unsigned()) {
            return false;
        }

        LexiconControlResult parsed;
        parsed.operation = parse_operation(object["operation"].get<std::string>());
        if (parsed.operation == LexiconOperation::kUnknown) {
            return false;
        }
        parsed.succeeded = object["succeeded"].get<bool>();
        parsed.error_code = object["error_code"].get<std::uint32_t>();
        if (parsed.operation == LexiconOperation::kQuery ||
            parsed.operation == LexiconOperation::kQuerySystemEntryStatus) {
            if (!read_size(object, "resource_total", &parsed.query.resource_total) ||
                !read_size(object, "match_total", &parsed.query.match_total) ||
                !read_size(object, "offset", &parsed.query.offset) ||
                !object.contains("has_more") || !object["has_more"].is_boolean() ||
                !object.contains("entries") || !object["entries"].is_array()) {
                return false;
            }
            parsed.query.has_more = object["has_more"].get<bool>();
            for (const auto& item : object["entries"]) {
                if (!item.is_object() || !item.contains("text") || !item["text"].is_string() ||
                    !item.contains("code") || !item["code"].is_string() ||
                    !item.contains("frequency") || !item["frequency"].is_number_integer() ||
                    !item.contains("sequence") || !item["sequence"].is_number_unsigned() ||
                    (item.contains("syllables") && !item["syllables"].is_string())) {
                    return false;
                }
                UserDictEntryInfo entry;
                entry.text = item["text"].get<std::string>();
                entry.code = item["code"].get<std::string>();
                entry.frequency = item["frequency"].get<int>();
                entry.sequence = item["sequence"].get<std::uint64_t>();
                if (item.contains("syllables")) {
                    entry.syllables = item["syllables"].get<std::string>();
                }
                parsed.query.entries.push_back(std::move(entry));
            }
        } else if (parsed.operation == LexiconOperation::kQueryCandidateOrder ||
                   parsed.operation == LexiconOperation::kSetCandidateOrder ||
                   parsed.operation == LexiconOperation::kClearCandidateOrder) {
            if (!object.contains("input_code") || !object["input_code"].is_string() ||
                !object.contains("version") || !object["version"].is_number_unsigned() ||
                !object.contains("has_more") || !object["has_more"].is_boolean() ||
                !object.contains("manual_entries") ||
                !decode_candidate_order_entries(object["manual_entries"],
                                                &parsed.candidate_order.manual_entries) ||
                !object.contains("entries") || !object["entries"].is_array()) {
                return false;
            }
            parsed.candidate_order.input_code = object["input_code"].get<std::string>();
            parsed.candidate_order.version = object["version"].get<std::uint64_t>();
            parsed.candidate_order.has_more = object["has_more"].get<bool>();
            for (const auto& item : object["entries"]) {
                CandidateOrderEntryInfo entry;
                if (!item.is_object() || !item.contains("text") || !item["text"].is_string() ||
                    !item.contains("code") || !item["code"].is_string() ||
                    !item.contains("syllables") || !item["syllables"].is_string() ||
                    !item.contains("reason") || !item["reason"].is_string() ||
                    !item.contains("available") || !item["available"].is_boolean() ||
                    !parse_candidate_order_reason(item["reason"].get<std::string>(),
                                                  &entry.reason)) {
                    return false;
                }
                entry.text = item["text"].get<std::string>();
                entry.code = item["code"].get<std::string>();
                entry.syllables = item["syllables"].get<std::string>();
                entry.available = item["available"].get<bool>();
                parsed.candidate_order.entries.push_back(std::move(entry));
            }
        }
        *result = std::move(parsed);
        return true;
    } catch (const json::exception&) {
        return false;
    }
}

LexiconControlClient::LexiconControlClient(int timeout_ms, const std::wstring& pipe_name)
    : timeout_ms_(timeout_ms)
    , pipe_name_(pipe_name) {}

bool LexiconControlClient::execute(const LexiconControlRequest& request,
                                    LexiconControlResult* result, int response_timeout_ms) const {
    if (!result) {
        return false;
    }
    std::string request_payload;
    if (!encode_lexicon_request(request, &request_payload)) {
        result->operation = request.operation;
        result->error_code = request_payload.size() > CONTROL_MAX_PAYLOAD ? ERROR_BUFFER_OVERFLOW
                                                                          : ERROR_INVALID_DATA;
        return false;
    }

    ControlMessage response;
    unsigned long transport_error = ERROR_SUCCESS;
    if (!send_control_request(ControlMessageType::kLexiconRequest, request_payload,
                              ControlMessageType::kLexiconResult, &response, &transport_error,
                              timeout_ms_, pipe_name_, response_timeout_ms) ||
        response.generation != ConfigGeneration{} ||
        !decode_lexicon_result(response.payload, result) ||
        result->operation != request.operation) {
        result->operation = request.operation;
        result->succeeded = false;
        result->error_code =
            transport_error == ERROR_SUCCESS ? ERROR_INVALID_DATA : transport_error;
        return false;
    }
    return result->succeeded;
}

bool LexiconControlClient::query(UserDictKind kind, const std::string& query, std::size_t offset,
                                  std::size_t limit, LexiconControlResult* result) const {
    return this->query(LexiconResource::kUserLexicon, kind, query, offset, limit, result);
}

bool LexiconControlClient::query(LexiconResource resource, UserDictKind kind,
                                  const std::string& query, std::size_t offset,
                                  std::size_t limit, LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kQuery;
    request.kind = kind;
    request.resource = resource;
    request.query = query;
    request.offset = offset;
    request.limit = limit;
    return execute(request, result);
}

bool LexiconControlClient::add_entry(UserDictKind kind, const std::string& text,
                                      const std::string& code,
                                      LexiconControlResult* result) const {
    return add_entry(kind, text, code, result, {});
}

bool LexiconControlClient::replace_entry(UserDictKind kind, const std::string& old_text,
                                          const std::string& old_code, const std::string& new_text,
                                          const std::string& new_code,
                                          LexiconControlResult* result) const {
    return replace_entry(kind, old_text, old_code, new_text, new_code, result, {});
}

bool LexiconControlClient::delete_entries(UserDictKind kind,
                                          const std::vector<LexiconEntryKey>& entries,
                                          LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kDelete;
    request.kind = kind;
    request.entries = entries;
    return execute(request, result);
}

bool LexiconControlClient::import_entries(UserDictKind kind, const std::string& source_path,
                                          LexiconControlResult* result) const {
    constexpr int kImportResponseTimeoutMs = 120000;
    LexiconControlRequest request;
    request.operation = LexiconOperation::kImport;
    request.kind = kind;
    request.source_path = source_path;
    return execute(request, result, kImportResponseTimeoutMs);
}

bool LexiconControlClient::save(UserDictKind kind, LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kSave;
    request.kind = kind;
    return execute(request, result);
}

bool LexiconControlClient::save_preferences(UserDictKind kind,
                                             LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kSave;
    request.kind = kind;
    request.resource = LexiconResource::kCandidatePreference;
    return execute(request, result);
}

bool LexiconControlClient::delete_preferences(UserDictKind kind,
                                              const std::vector<LexiconEntryKey>& entries,
                                              LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kDelete;
    request.kind = kind;
    request.resource = LexiconResource::kCandidatePreference;
    request.entries = entries;
    return execute(request, result);
}

bool LexiconControlClient::clear_preferences(UserDictKind kind,
                                              LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kClear;
    request.kind = kind;
    request.resource = LexiconResource::kCandidatePreference;
    return execute(request, result);
}

bool LexiconControlClient::query_system_entry_status(
    UserDictKind kind, const std::vector<std::string>& texts,
    LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kQuerySystemEntryStatus;
    request.kind = kind;
    request.resource = LexiconResource::kDisabledSystemLexicon;
    request.texts = texts;
    return execute(request, result);
}

bool LexiconControlClient::disable_system_entry(UserDictKind kind, const std::string& text,
                                                LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kDisableSystemEntry;
    request.kind = kind;
    request.resource = LexiconResource::kDisabledSystemLexicon;
    request.text = text;
    return execute(request, result);
}

bool LexiconControlClient::restore_system_entry(UserDictKind kind, const std::string& text,
                                                LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kRestoreSystemEntry;
    request.kind = kind;
    request.resource = LexiconResource::kDisabledSystemLexicon;
    request.text = text;
    return execute(request, result);
}

bool LexiconControlClient::query_exact_user_entries(UserDictKind kind, const std::string& text,
                                                    std::size_t limit,
                                                    LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kQuery;
    request.kind = kind;
    request.resource = LexiconResource::kUserLexicon;
    request.query = text;
    request.exact_text = true;
    request.limit = limit;
    return execute(request, result);
}

bool LexiconControlClient::query_candidate_order(UserDictKind kind, const std::string& code,
                                                 std::size_t limit,
                                                 LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kQueryCandidateOrder;
    request.kind = kind;
    request.resource = LexiconResource::kManualCandidateOrder;
    request.code = code;
    request.limit = limit;
    return execute(request, result);
}

bool LexiconControlClient::set_candidate_order(
    UserDictKind kind, const std::string& code,
    const std::vector<ManualCandidateOrderEntry>& entries, std::uint64_t expected_version,
    LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kSetCandidateOrder;
    request.kind = kind;
    request.resource = LexiconResource::kManualCandidateOrder;
    request.code = code;
    request.candidate_order = entries;
    request.expected_version = expected_version;
    return execute(request, result);
}

bool LexiconControlClient::clear_candidate_order(UserDictKind kind, const std::string& code,
                                                 std::uint64_t expected_version,
                                                 LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kClearCandidateOrder;
    request.kind = kind;
    request.resource = LexiconResource::kManualCandidateOrder;
    request.code = code;
    request.expected_version = expected_version;
    return execute(request, result);
}

bool LexiconControlClient::clear_profile_stats(LexiconControlResult* result) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kClearProfileStats;
    return execute(request, result);
}

bool LexiconControlClient::add_entry(UserDictKind kind, const std::string& text,
                                     const std::string& code, LexiconControlResult* result,
                                     const std::string& syllables) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kAdd;
    request.kind = kind;
    request.text = text;
    request.code = code;
    request.syllables = syllables;
    return execute(request, result);
}

bool LexiconControlClient::replace_entry(UserDictKind kind, const std::string& old_text,
                                         const std::string& old_code, const std::string& new_text,
                                         const std::string& new_code, LexiconControlResult* result,
                                         const std::string& syllables) const {
    LexiconControlRequest request;
    request.operation = LexiconOperation::kReplace;
    request.kind = kind;
    request.old_text = old_text;
    request.old_code = old_code;
    request.text = new_text;
    request.code = new_code;
    request.syllables = syllables;
    return execute(request, result);
}

} // namespace cxxime
