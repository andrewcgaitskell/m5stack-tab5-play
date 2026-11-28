#include "api_model.h"

#include <cJSON.h>

namespace {

// Number or null: returns true and sets out only for a number.
bool get_number(const cJSON* obj, const char* key, float& out)
{
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsNumber(item)) return false;
    out = (float)item->valuedouble;
    return true;
}

std::string get_string(const cJSON* obj, const char* key)
{
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

}  // namespace

bool parse_sensors(const char* json, std::vector<Sensor>& out)
{
    cJSON* root = cJSON_Parse(json);
    if (!root) return false;

    const cJSON* list = cJSON_GetObjectItemCaseSensitive(root, "sensors");
    if (!cJSON_IsArray(list)) {
        cJSON_Delete(root);
        return false;
    }

    std::vector<Sensor> sensors;
    const cJSON* item;
    cJSON_ArrayForEach(item, list) {
        Sensor s;
        s.name = get_string(item, "name");
        s.history = get_string(item, "history");
        if (s.name.empty() || s.history.empty()) continue;  // unusable entry
        s.source = get_string(item, "source");
        s.has_value = get_number(item, "value", s.value);
        s.has_target = get_number(item, "target", s.target);
        const cJSON* seen = cJSON_GetObjectItemCaseSensitive(item, "seen");
        if (cJSON_IsNumber(seen)) s.seen = (int64_t)seen->valuedouble;
        sensors.push_back(std::move(s));
    }

    cJSON_Delete(root);
    out = std::move(sensors);
    return true;
}

bool parse_history(const char* json, History& out)
{
    cJSON* root = cJSON_Parse(json);
    if (!root) return false;

    const cJSON* points = cJSON_GetObjectItemCaseSensitive(root, "points");
    if (!cJSON_IsArray(points)) {
        cJSON_Delete(root);
        return false;
    }

    History h;
    h.name = get_string(root, "name");
    float hours = 0;
    if (get_number(root, "hours", hours)) h.hours = (int)hours;
    h.has_target = get_number(root, "target", h.target);

    h.points.reserve(cJSON_GetArraySize(points));
    const cJSON* p;
    cJSON_ArrayForEach(p, points) {
        const cJSON* t = cJSON_GetArrayItem(p, 0);
        const cJSON* c = cJSON_GetArrayItem(p, 1);
        if (cJSON_IsNumber(t) && cJSON_IsNumber(c)) {
            h.points.push_back({(int64_t)t->valuedouble, (float)c->valuedouble});
        }
    }

    cJSON_Delete(root);
    out = std::move(h);
    return true;
}
