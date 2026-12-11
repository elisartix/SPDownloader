#include "manifest.h"

#include "crypto.h"
#include "util.h"
#include <set>
#include <algorithm>

namespace spdl {

GameData parseGameData(const json::Value& value) {
    GameData g;
    if (const auto* v = value.find("appId")) g.appId = v->asString();
    if (const auto* v = value.find("region")) g.region = v->asString();
    if (const auto* v = value.find("env")) g.env = v->asString();
    if (const auto* v = value.find("launchPlatform")) g.launchPlatform = v->asString();
    if (const auto* v = value.find("requiredDiskSpace")) g.requiredDiskSpace = static_cast<uint64_t>(v->asInt64(0));
    if (const auto* v = value.find("openCdnAuth")) g.openCdnAuth = v->asBool(false);

    if (const auto* version = value.find("version")) {
        if (const auto* c = version->find("current")) g.currentVersion = c->asString();
        if (const auto* c = version->find("client")) g.clientVersion = c->asString();
        if (const auto* c = version->find("needUpdateMainPackage")) g.needUpdateMainPackage = c->asBool(false);
    }
    if (const auto* strat = value.find("updateStrategy")) {
        if (const auto* t = strat->find("type")) g.updateType = t->asString();
    }
    if (const auto* m = value.find("fullPackageManifest")) {
        if (const auto* u = m->find("manifestFileUrl")) g.manifestFileUrl = u->asString();
        if (const auto* h = m->find("manifestFileMd5")) g.manifestFileMd5 = h->asString();
    }
    if (const auto* m = value.find("fileListManifest")) {
        if (const auto* u = m->find("manifestFileUrl")) g.fileListManifestUrl = u->asString();
        if (const auto* h = m->find("manifestFileMd5")) g.fileListManifestMd5 = h->asString();
    }
    if (const auto* nodes = value.find("mainPackageCdnNodes")) {
        if (nodes->isArray()) {
            for (const auto& n : nodes->array) {
                std::string s = n.asString();
                if (!s.empty()) g.cdnNodes.push_back(s);
            }
        }
    }
    return g;
}

Manifest parseManifest(const json::Value& value) {
    Manifest m;
    if (const auto* v = value.find("version")) m.version = v->asString();

    const json::Value* fp = value.find("full_package");
    if (!fp) fail("manifest is missing full_package");
    if (const auto* cc = fp->find("chunk_count")) m.chunkCount = static_cast<int>(cc->asInt64(0));
    const json::Value* chunks = fp->find("chunks");
    if (!chunks || !chunks->isArray()) fail("manifest full_package.chunks is missing");

    std::set<int> indices;
    std::set<std::string> names;

    for (const auto& c : chunks->array) {
        Chunk chunk;
        if (const auto* v = c.find("index")) chunk.index = static_cast<int>(v->asInt64(0));
        if (const auto* v = c.find("offset")) chunk.offset = static_cast<uint64_t>(v->asInt64(0));
        if (const auto* v = c.find("size")) chunk.size = static_cast<uint64_t>(v->asInt64(0));
        if (const auto* v = c.find("full_md5")) chunk.md5 = v->asString();
        if (const auto* v = c.find("file_name")) chunk.fileName = v->asString();
        if (const auto* v = c.find("url")) chunk.url = v->asString();
        if (chunk.index <= 0 || chunk.fileName.empty() || chunk.url.empty()) {
            fail("manifest contains an invalid chunk entry");
        }
        if (chunk.size == 0 || chunk.fileName == "." || chunk.fileName == ".." ||
            chunk.fileName.find_first_of("/\\:") != std::string::npos ||
            chunk.fileName.back() == '.' || chunk.fileName.back() == ' ') {
            fail("manifest contains an unsafe filename or empty chunk");
        }
        if (!indices.insert(chunk.index).second || !names.insert(util::toLower(chunk.fileName)).second)
            fail("manifest contains duplicate chunks");
        m.chunks.push_back(std::move(chunk));
    }
    if (m.chunkCount <= 0) m.chunkCount = static_cast<int>(m.chunks.size());
    if (m.chunks.empty()) fail("manifest contains no chunks");
    if (m.chunkCount != static_cast<int>(m.chunks.size())) fail("manifest chunk count mismatch");
    std::sort(m.chunks.begin(), m.chunks.end(), [](const Chunk& a, const Chunk& b) { return a.index < b.index; });
    for (size_t i = 0; i < m.chunks.size(); ++i)
        if (m.chunks[i].index != static_cast<int>(i + 1)) fail("manifest chunk indices must be consecutive");
    return m;
}

JsonDocument decryptManifestDocument(const std::string& raw, const std::string& keyB64,
                                     const std::string& ivB64) {
    std::string text = util::trim(raw);
    if (text.empty()) fail("manifest is empty");
    json::Value outer = json::parse(text);

    if (outer.find("full_package")) {
        return JsonDocument{std::move(outer), text};
    }

    const json::Value* enc = outer.find("encryptData");
    if (!enc || !enc->isString()) fail("manifest has neither full_package nor encryptData");
    if (keyB64.empty() || ivB64.empty()) {
        fail("encrypted manifest: supply --manifest-key and --manifest-iv, or configure manifest-crypto.ini");
    }

    Bytes key = crypto::base64Decode(keyB64);
    Bytes iv = crypto::base64Decode(ivB64);
    Bytes cipher = crypto::base64Decode(enc->asString());
    Bytes plain = crypto::aesCbcDecrypt(key, iv, cipher);
    std::string plainText(plain.begin(), plain.end());
    return JsonDocument{json::parse(plainText), plainText};
}

uint64_t totalSize(const Manifest& manifest) {
    uint64_t total = 0;
    for (const auto& c : manifest.chunks) total += c.size;
    return total;
}

std::string joinUrl(const std::string& base, const std::string& relative) {
    if (relative.rfind("http://", 0) == 0 || relative.rfind("https://", 0) == 0) return relative;
    if (base.empty()) return relative;
    if (base.back() == '/' && !relative.empty() && relative.front() == '/') {
        return base + relative.substr(1);
    }
    if (base.back() != '/' && (relative.empty() || relative.front() != '/')) {
        return base + "/" + relative;
    }
    return base + relative;
}

} // namespace spdl
