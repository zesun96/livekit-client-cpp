#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace livekit::core::detail {

inline std::string ResolveSubscriberTrackSid(const std::map<std::string, std::string>& mid_to_sid,
                                             const std::optional<std::string>& mid,
                                             const std::vector<std::string>& stream_ids,
                                             const std::string& track_id) {
	if (mid) {
		const auto mapped = mid_to_sid.find(*mid);
		if (mapped != mid_to_sid.end() && !mapped->second.empty()) {
			return mapped->second;
		}
	}

	// Older servers pack the current SID into PA_...|TR_... instead of sending a MID map.
	// WebRTC keeps the original track ID when a receiver is reused after republishing.
	std::string_view packed_sid;
	for (std::string_view stream : stream_ids) {
		const auto separator = stream.find('|');
		if (!stream.starts_with("PA_") || separator == stream.npos || separator <= 3) {
			continue;
		}
		const auto sid = stream.substr(separator + 1);
		if (!sid.starts_with("TR_") || sid.size() <= 3 || sid.find('|') != sid.npos) {
			continue;
		}
		if (!packed_sid.empty() && packed_sid != sid) {
			return track_id;
		}
		packed_sid = sid;
	}
	return packed_sid.empty() ? track_id : std::string(packed_sid);
}

} // namespace livekit::core::detail
