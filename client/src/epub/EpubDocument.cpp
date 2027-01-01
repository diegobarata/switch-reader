#include "EpubDocument.hpp"

#include <miniz.h>
#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <unordered_map>

namespace sr {

namespace {

std::string urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() &&
            std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            char hex[3] = {s[i + 1], s[i + 2], '\0'};
            out.push_back(static_cast<char>(std::strtol(hex, nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string dirName(const std::string& path) {
    size_t pos = path.find_last_of('/');
    return (pos == std::string::npos) ? "" : path.substr(0, pos);
}

std::string normalizeZipPath(const std::string& baseDir, const std::string& rawHref) {
    std::string href = urlDecode(rawHref);
    size_t hash = href.find('#');
    if (hash != std::string::npos) href = href.substr(0, hash);
    for (char& c : href) if (c == '\\') c = '/';

    std::string combined = (!href.empty() && href[0] == '/')
        ? href.substr(1)
        : (baseDir.empty() ? href : (baseDir + "/" + href));

    std::vector<std::string> parts;
    size_t start = 0;
    while (start < combined.size()) {
        size_t slash = combined.find('/', start);
        std::string seg = (slash == std::string::npos) ? combined.substr(start) : combined.substr(start, slash - start);
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(std::move(seg));
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }

    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return out;
}

std::string localName(const char* qname) {
    if (!qname) return "";
    const char* colon = std::strchr(qname, ':');
    return colon ? std::string(colon + 1) : std::string(qname);
}

pugi::xml_node findFirstLocal(const pugi::xml_node& root, const char* target) {
    for (auto it = root.begin(); it != root.end(); ++it) {
        if (localName(it->name()) == target) return *it;
        pugi::xml_node nested = findFirstLocal(*it, target);
        if (nested) return nested;
    }
    return pugi::xml_node();
}

} // namespace

struct EpubDocument::Impl {
    mz_zip_archive zip {};
};

EpubDocument::EpubDocument() : impl_(new Impl()) {}

EpubDocument::~EpubDocument() {
    close();
    delete impl_;
}

bool EpubDocument::readEntry(const std::string& zipPath, std::string& out) {
    if (!isOpen_) return false;
    int idx = mz_zip_reader_locate_file(&impl_->zip, zipPath.c_str(), nullptr, 0);
    if (idx < 0) return false;
    size_t sz = 0;
    void* buf = mz_zip_reader_extract_to_heap(&impl_->zip, static_cast<mz_uint>(idx), &sz, 0);
    if (!buf) return false;
    out.assign(static_cast<const char*>(buf), sz);
    mz_free(buf);
    return true;
}

bool EpubDocument::open(const std::string& epubPath) {
    close();
    std::memset(&impl_->zip, 0, sizeof(impl_->zip));
    if (!mz_zip_reader_init_file(&impl_->zip, epubPath.c_str(), 0)) {
        return false;
    }
    isOpen_ = true;

    // 1. Locate OPF via META-INF/container.xml
    std::string opfPath;
    std::string containerXml;
    if (readEntry("META-INF/container.xml", containerXml)) {
        pugi::xml_document cdoc;
        if (cdoc.load_buffer(containerXml.data(), containerXml.size())) {
            pugi::xml_node rootfile = findFirstLocal(cdoc, "rootfile");
            if (rootfile) opfPath = rootfile.attribute("full-path").as_string();
        }
    }
    if (opfPath.empty()) {
        mz_uint n = mz_zip_reader_get_num_files(&impl_->zip);
        for (mz_uint i = 0; i < n; ++i) {
            mz_zip_archive_file_stat st;
            if (mz_zip_reader_file_stat(&impl_->zip, i, &st)) {
                std::string name = st.m_filename;
                if (name.size() >= 4 && name.substr(name.size() - 4) == ".opf") {
                    opfPath = name;
                    break;
                }
            }
        }
    }
    if (opfPath.empty()) {
        close();
        return false;
    }

    // 2. Parse OPF
    std::string opfXml;
    if (!readEntry(opfPath, opfXml)) {
        close();
        return false;
    }

    pugi::xml_document opfDoc;
    if (!opfDoc.load_buffer(opfXml.data(), opfXml.size())) {
        close();
        return false;
    }

    std::string opfDir = dirName(opfPath);
    pugi::xml_node pkg = findFirstLocal(opfDoc, "package");
    if (!pkg) pkg = opfDoc;

    pugi::xml_node metadata = findFirstLocal(pkg, "metadata");
    if (metadata) {
        if (auto t = findFirstLocal(metadata, "title")) title_ = t.child_value();
        if (auto a = findFirstLocal(metadata, "creator")) author_ = a.child_value();
    }
    if (title_.empty()) {
        size_t sl = epubPath.find_last_of("/\\");
        title_ = (sl == std::string::npos) ? epubPath : epubPath.substr(sl + 1);
    }
    if (author_.empty()) author_ = "Desconhecido";

    struct ManifestItem {
        std::string href;
        std::string mediaType;
        std::string properties;
    };
    std::unordered_map<std::string, ManifestItem> manifest;
    std::string navPath, ncxPath;

    if (auto man = findFirstLocal(pkg, "manifest")) {
        for (const auto& item : man.children()) {
            if (localName(item.name()) != "item") continue;
            std::string id = item.attribute("id").as_string();
            std::string href = item.attribute("href").as_string();
            std::string mt = item.attribute("media-type").as_string();
            std::string props = item.attribute("properties").as_string();
            if (id.empty()) continue;
            std::string resolved = normalizeZipPath(opfDir, href);
            manifest[id] = {resolved, mt, props};
            if (props.find("nav") != std::string::npos && navPath.empty()) navPath = resolved;
            if ((mt == "application/x-dtbncx+xml" || (resolved.size() >= 4 && resolved.substr(resolved.size() - 4) == ".ncx")) && ncxPath.empty()) {
                ncxPath = resolved;
            }
        }
    }

    // 3. Extract TOC titles (EPUB3 nav -> EPUB2 NCX fallback)
    std::unordered_map<std::string, std::string> tocTitles;
    if (!navPath.empty()) {
        std::string navXml;
        if (readEntry(navPath, navXml)) {
            pugi::xml_document ndoc;
            if (ndoc.load_buffer(navXml.data(), navXml.size())) {
                std::string navDir = dirName(navPath);
                std::function<void(const pugi::xml_node&)> scan = [&](const pugi::xml_node& n) {
                    if (localName(n.name()) == "a") {
                        std::string href = n.attribute("href").as_string();
                        std::string label = n.text().as_string();
                        if (label.empty()) {
                            for (auto c : n.children()) label += c.value();
                        }
                        std::string res = normalizeZipPath(navDir, href);
                        if (!res.empty() && !label.empty() && tocTitles.find(res) == tocTitles.end()) {
                            tocTitles[res] = label;
                        }
                    }
                    for (auto c : n.children()) scan(c);
                };
                scan(ndoc);
            }
        }
    }
    if (tocTitles.empty() && !ncxPath.empty()) {
        std::string ncxXml;
        if (readEntry(ncxPath, ncxXml)) {
            pugi::xml_document ndoc;
            if (ndoc.load_buffer(ncxXml.data(), ncxXml.size())) {
                std::string ncxDir = dirName(ncxPath);
                std::function<void(const pugi::xml_node&)> scan = [&](const pugi::xml_node& n) {
                    if (localName(n.name()) == "navPoint") {
                        auto nl = findFirstLocal(n, "text");
                        auto ct = findFirstLocal(n, "content");
                        if (nl && ct) {
                            std::string res = normalizeZipPath(ncxDir, ct.attribute("src").as_string());
                            std::string lbl = nl.child_value();
                            if (!res.empty() && !lbl.empty() && tocTitles.find(res) == tocTitles.end()) {
                                tocTitles[res] = lbl;
                            }
                        }
                    }
                    for (auto c : n.children()) scan(c);
                };
                scan(ndoc);
            }
        }
    }

    // 4. Build Spine
    if (auto sp = findFirstLocal(pkg, "spine")) {
        for (const auto& ir : sp.children()) {
            if (localName(ir.name()) != "itemref") continue;
            std::string linear = ir.attribute("linear").as_string("yes");
            if (linear == "no") continue;
            std::string idref = ir.attribute("idref").as_string();
            auto it = manifest.find(idref);
            if (it == manifest.end()) continue;
            if (it->second.properties.find("nav") != std::string::npos) continue;
            TocEntry entry;
            entry.chapterIndex = static_cast<int>(spine_.size());
            entry.zipPath = it->second.href;
            auto tt = tocTitles.find(entry.zipPath);
            entry.title = (tt != tocTitles.end()) ? tt->second : ("Capítulo " + std::to_string(entry.chapterIndex + 1));
            spine_.push_back(std::move(entry));
        }
    }

    return !spine_.empty();
}

void EpubDocument::close() {
    if (isOpen_) {
        mz_zip_reader_end(&impl_->zip);
        isOpen_ = false;
    }
    spine_.clear();
    title_.clear();
    author_.clear();
}

ChapterContent EpubDocument::loadChapter(int chapterIndex) {
    if (!isOpen_ || chapterIndex < 0 || chapterIndex >= static_cast<int>(spine_.size())) {
        return {};
    }
    const TocEntry& entry = spine_[static_cast<size_t>(chapterIndex)];
    std::string raw;
    if (!readEntry(entry.zipPath, raw)) {
        return {};
    }
    return parseXhtmlChapter(raw, chapterIndex, entry.title);
}

} // namespace sr
