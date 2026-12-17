#pragma once

// Safety rules for "Move data" when the memory stick folder changes.
//
// PPSSPP's mover always works on the PSP folder: the chosen folder itself if
// it is named "PSP", otherwise its "PSP" subfolder. If the old and new PSP
// folders are the same folder, or one lies inside the other, the move ends up
// moving the PSP folder into itself; Android refuses part of it and a later
// move can lose files (seen on a Samsung, v1.0.0). These pure string rules
// decide when a move must not run. Folder strings are normalized so a native
// path ("/storage/emulated/0/Psp Games") and an Android document id
// ("primary:Psp Games") compare equal.

#include <cctype>
#include <string>
#include <string_view>

namespace MemStickSafety {

enum class Relation {
	Separate,      // Safe to move between them.
	Same,          // Same PSP folder.
	NewInsideOld,  // The new PSP folder is inside the old one.
	OldInsideNew,  // The old PSP folder is inside the new one.
};

// Lowercase (Android shared storage and Windows ignore case), forward
// slashes, no trailing slash, "/sdcard" spelled as "/storage/emulated/0".
inline std::string NormalizeFolder(std::string_view path) {
	std::string out;
	out.reserve(path.size());
	for (char c : path) {
		const char lower = (char)tolower((unsigned char)c);
		if (lower == '\\' || lower == '/') {
			if (out.empty() || out.back() != '/') out.push_back('/');
		} else {
			out.push_back(lower);
		}
	}
	while (out.size() > 1 && out.back() == '/') out.pop_back();
	const std::string sdcard = "/sdcard";
	if (out.compare(0, sdcard.size(), sdcard) == 0 && (out.size() == sdcard.size() || out[sdcard.size()] == '/'))
		out = "/storage/emulated/0" + out.substr(sdcard.size());
	return out;
}

// Android external storage document ids: "primary:Psp Games/PSP" is
// /storage/emulated/0/Psp Games/PSP, "485E-F4BA:PSP" is /storage/485E-F4BA/PSP.
// Other providers keep their own namespace.
inline std::string DocumentIdToFolder(std::string_view provider, std::string_view documentId) {
	const size_t colon = documentId.find(':');
	if (provider == "com.android.externalstorage.documents" && colon != std::string_view::npos) {
		const std::string_view volume = documentId.substr(0, colon);
		const std::string_view rest = documentId.substr(colon + 1);
		std::string root = volume == "primary" ? "/storage/emulated/0" : "/storage/" + std::string(volume);
		return NormalizeFolder(rest.empty() ? root : root + "/" + std::string(rest));
	}
	return NormalizeFolder("content:" + std::string(provider) + "/" + std::string(documentId));
}

inline std::string LastComponent(const std::string &folder) {
	const size_t slash = folder.rfind('/');
	return slash == std::string::npos ? folder : folder.substr(slash + 1);
}

// The folder the mover actually reads or writes (normalized input).
inline std::string PspFolder(const std::string &memstickFolder) {
	if (LastComponent(memstickFolder) == "psp") return memstickFolder;
	return memstickFolder == "/" ? "/psp" : memstickFolder + "/psp";
}

// True if child is parent or lies inside it (whole path components only:
// "a/psp2" is not inside "a/psp").
inline bool IsSameOrInside(const std::string &child, const std::string &parent) {
	if (child.compare(0, parent.size(), parent) != 0) return false;
	return child.size() == parent.size() || child[parent.size()] == '/' || (!parent.empty() && parent.back() == '/');
}

// Normalized memory stick folders and the PSP folders the app really uses for
// them in, relation out. (On Android a picked folder named PSP is only treated
// as the PSP folder itself at the top of a storage volume; deeper ones get a
// PSP subfolder. The caller passes what the app actually resolves.)
inline Relation RelateFolders(const std::string &oldMemstick, const std::string &oldPsp, const std::string &newMemstick, const std::string &newPsp) {
	if (oldPsp == newPsp || oldMemstick == newMemstick) return Relation::Same;
	if (IsSameOrInside(newPsp, oldPsp) || IsSameOrInside(newMemstick, oldPsp)) return Relation::NewInsideOld;
	if (IsSameOrInside(oldPsp, newPsp) || IsSameOrInside(oldMemstick, newPsp)) return Relation::OldInsideNew;
	return Relation::Separate;
}

// Same, with the PSP folders derived from the folder names.
inline Relation Relate(const std::string &oldMemstick, const std::string &newMemstick) {
	const std::string oldPsp = PspFolder(oldMemstick), newPsp = PspFolder(newMemstick);
	if (oldPsp == newPsp || oldMemstick == newMemstick) return Relation::Same;
	if (IsSameOrInside(newPsp, oldPsp) || IsSameOrInside(newMemstick, oldPsp)) return Relation::NewInsideOld;
	if (IsSameOrInside(oldPsp, newPsp) || IsSameOrInside(oldMemstick, newPsp)) return Relation::OldInsideNew;
	return Relation::Separate;
}

}  // namespace MemStickSafety
