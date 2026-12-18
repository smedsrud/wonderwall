#include "core/ui/video_places.h"

#include "core/json/json.h"

#include <algorithm>
#include <cmath>

namespace ww::ui {

bool VideoPlaces::remember(const std::string &address, double time, double duration, std::int64_t now)
{
    if (address.empty() || !std::isfinite(time) || !std::isfinite(duration) || duration < kMinDuration)
        return false;
    const auto it = std::find_if(entries_.begin(), entries_.end(),
                                 [&](const Entry &e) { return e.address == address; });
    if (time < kMargin || time > duration - kMargin) { // from the start next time
        if (it == entries_.end())
            return false;
        entries_.erase(it);
        return true;
    }
    if (it != entries_.end()) {
        const bool same = std::fabs(it->place.time - time) < 0.5 && it->place.duration == duration;
        entries_.erase(it);
        entries_.insert(entries_.begin(), Entry{address, {time, duration}, now});
        return !same;
    }
    entries_.insert(entries_.begin(), Entry{address, {time, duration}, now});
    if (entries_.size() > kMaxPlaces)
        entries_.resize(kMaxPlaces);
    return true;
}

std::optional<VideoPlaces::Place> VideoPlaces::placeFor(const std::string &address) const
{
    for (const auto &e : entries_)
        if (e.address == address)
            return e.place;
    return std::nullopt;
}

std::string VideoPlaces::toJson() const
{
    json::Value list = json::Value::array();
    for (const auto &e : entries_) {
        json::Value item = json::Value::object();
        item.set("address", json::Value::string(e.address));
        item.set("time", json::Value::number(std::round(e.place.time * 10) / 10));
        item.set("duration", json::Value::number(std::round(e.place.duration * 10) / 10));
        item.set("when", json::Value::number(static_cast<double>(e.when)));
        list.push(std::move(item));
    }
    json::Value root = json::Value::object();
    root.set("version", json::Value::number(1));
    root.set("videos", std::move(list));
    return json::serialize(root);
}

bool VideoPlaces::fromJson(const std::string &text, std::int64_t now)
{
    entries_.clear();
    json::Value root;
    if (!json::parse(text, &root))
        return false;
    const json::Value *videos = root.find("videos");
    if (!videos || !videos->isArray())
        return false;
    for (const auto &item : videos->asArray()) {
        const json::Value *address = item.find("address"), *time = item.find("time"),
                          *duration = item.find("duration"), *when = item.find("when");
        if (!address || !address->isString() || !time || !time->isNumber() || !duration || !duration->isNumber() ||
            !when || !when->isNumber())
            continue;
        const auto at = static_cast<std::int64_t>(when->asNumber());
        if (now - at > kMaxAgeSeconds || entries_.size() >= kMaxPlaces)
            continue;
        const double t = time->asNumber(), d = duration->asNumber();
        if (address->asString().empty() || d < kMinDuration || t < kMargin || t > d - kMargin)
            continue;
        entries_.push_back(Entry{address->asString(), {t, d}, at});
    }
    return true;
}

} // namespace ww::ui
