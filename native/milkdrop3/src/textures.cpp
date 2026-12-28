// Wavedeck MilkDrop 3 engine - textures for pixel-shader presets (see textures.h).
#include "textures.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_LINEAR
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace md3 {

typedef uint32_t DWORD;

// in MilkDrop's order of preference ("jpg dds png tga bmp dib"), then what stb also reads
static const char *kTexExts[] = {"jpg", "dds", "png", "tga", "bmp", "dib", "jpeg", "jfif", "gif"};

static std::string Lower(const std::string &s)
{
    std::string r = s;
    for (auto &c : r) c = (char)tolower((unsigned char)c);
    return r;
}

static bool HasTexExt(const std::string &lowerName)
{
    size_t d = lowerName.rfind('.');
    if (d == std::string::npos) return false;
    std::string e = lowerName.substr(d + 1);
    for (const char *x : kTexExts)
        if (e == x) return true;
    return false;
}

unsigned TextureManager::Rand()
{
    // xorshift32
    m_rng ^= m_rng << 13;
    m_rng ^= m_rng >> 17;
    m_rng ^= m_rng << 5;
    return m_rng;
}

// ------------------------------------------------------------------ noise (vis_milk2)
static float fCubicInterpolate(float y0, float y1, float y2, float y3, float t)
{
    float a0, a1, a2, a3, t2;
    t2 = t * t;
    a0 = y3 - y2 - y0 + y1;
    a1 = y0 - y1 - a0;
    a2 = y2 - y0;
    a3 = y1;
    return (a0 * t * t2 + a1 * t2 + a2 * t + a3);
}

static DWORD dwCubicInterpolate(DWORD y0, DWORD y1, DWORD y2, DWORD y3, float t)
{
    // performs cubic interpolation on a D3DCOLOR value.
    DWORD ret = 0;
    DWORD shift = 0;
    for (int i = 0; i < 4; i++) {
        float f = fCubicInterpolate(((y0 >> shift) & 0xFF) / 255.0f, ((y1 >> shift) & 0xFF) / 255.0f,
                                    ((y2 >> shift) & 0xFF) / 255.0f, ((y3 >> shift) & 0xFF) / 255.0f, t);
        if (f < 0) f = 0;
        if (f > 1) f = 1;
        ret |= ((DWORD)(f * 255)) << shift;
        shift += 8;
    }
    return ret;
}

bool TextureManager::AddNoiseTex(const char *szTexName, int size, int zoom_factor)
{
    // size = width & height of the texture;
    // zoom_factor = how zoomed-in the texture features should be.
    //           1 = random noise;  2 = smoothed (interp);  4/8/16... = cubic interp.
    std::vector<DWORD> bits((size_t)size * size);
    DWORD *dst = bits.data();
    int dwords_per_line = size;
    int RANGE = (zoom_factor > 1) ? 216 : 256;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            dst[x] = (((DWORD)(Rand() % RANGE) + RANGE / 2) << 24) | (((DWORD)(Rand() % RANGE) + RANGE / 2) << 16) |
                     (((DWORD)(Rand() % RANGE) + RANGE / 2) << 8) | (((DWORD)(Rand() % RANGE) + RANGE / 2));
        }
        // swap some pixels randomly, to improve 'randomness'
        for (int x = 0; x < size; x++) {
            int x1 = Rand() % size;
            int x2 = Rand() % size;
            std::swap(dst[x1], dst[x2]);
        }
        dst += dwords_per_line;
    }

    // smoothing
    if (zoom_factor > 1) {
        DWORD *d = bits.data();
        // first go ACROSS, blending cubically on X, but only on the main lines.
        for (int y = 0; y < size; y += zoom_factor)
            for (int x = 0; x < size; x++)
                if (x % zoom_factor) {
                    int base_x = (x / zoom_factor) * zoom_factor + size;
                    int base_y = y * dwords_per_line;
                    DWORD y0 = d[base_y + ((base_x - zoom_factor) % size)];
                    DWORD y1 = d[base_y + ((base_x) % size)];
                    DWORD y2 = d[base_y + ((base_x + zoom_factor) % size)];
                    DWORD y3 = d[base_y + ((base_x + zoom_factor * 2) % size)];
                    float t = (x % zoom_factor) / (float)zoom_factor;
                    d[y * dwords_per_line + x] = dwCubicInterpolate(y0, y1, y2, y3, t);
                }
        // next go down, doing cubic interp along Y, on every line.
        for (int x = 0; x < size; x++)
            for (int y = 0; y < size; y++)
                if (y % zoom_factor) {
                    int base_y = (y / zoom_factor) * zoom_factor + size;
                    DWORD y0 = d[((base_y - zoom_factor) % size) * dwords_per_line + x];
                    DWORD y1 = d[((base_y) % size) * dwords_per_line + x];
                    DWORD y2 = d[((base_y + zoom_factor) % size) * dwords_per_line + x];
                    DWORD y3 = d[((base_y + zoom_factor * 2) % size) * dwords_per_line + x];
                    float t = (y % zoom_factor) / (float)zoom_factor;
                    d[y * dwords_per_line + x] = dwCubicInterpolate(y0, y1, y2, y3, t);
                }
    }

    TexInfo x;
    glGenTextures(1, &x.tex);
    glBindTexture(GL_TEXTURE_2D, x.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_BGRA, GL_UNSIGNED_BYTE, bits.data());
    glGenerateMipmap(GL_TEXTURE_2D);   // D3DUSAGE_AUTOGENMIPMAP
    glBindTexture(GL_TEXTURE_2D, 0);
    x.name = szTexName;
    x.key = Lower(x.name);
    x.w = x.h = size;
    x.d = 1;
    x.evictable = false;
    x.age = m_nPresetsLoadedTotal;
    m_textures.push_back(x);
    return true;
}

bool TextureManager::AddNoiseVol(const char *szTexName, int size, int zoom_factor)
{
    std::vector<DWORD> bits((size_t)size * size * size);
    int dwords_per_slice = size * size;
    int dwords_per_line = size;
    int RANGE = (zoom_factor > 1) ? 216 : 256;
    for (int z = 0; z < size; z++) {
        DWORD *dst = bits.data() + z * dwords_per_slice;
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                dst[x] = (((DWORD)(Rand() % RANGE) + RANGE / 2) << 24) | (((DWORD)(Rand() % RANGE) + RANGE / 2) << 16) |
                         (((DWORD)(Rand() % RANGE) + RANGE / 2) << 8) | (((DWORD)(Rand() % RANGE) + RANGE / 2));
            }
            for (int x = 0; x < size; x++) {
                int x1 = Rand() % size;
                int x2 = Rand() % size;
                std::swap(dst[x1], dst[x2]);
            }
            dst += dwords_per_line;
        }
    }
    if (zoom_factor > 1) {
        DWORD *d = bits.data();
        // first go ACROSS, blending cubically on X, but only on the main lines.
        for (int z = 0; z < size; z += zoom_factor)
            for (int y = 0; y < size; y += zoom_factor)
                for (int x = 0; x < size; x++)
                    if (x % zoom_factor) {
                        int base_x = (x / zoom_factor) * zoom_factor + size;
                        int base_y = z * dwords_per_slice + y * dwords_per_line;
                        DWORD y0 = d[base_y + ((base_x - zoom_factor) % size)];
                        DWORD y1 = d[base_y + ((base_x) % size)];
                        DWORD y2 = d[base_y + ((base_x + zoom_factor) % size)];
                        DWORD y3 = d[base_y + ((base_x + zoom_factor * 2) % size)];
                        float t = (x % zoom_factor) / (float)zoom_factor;
                        d[z * dwords_per_slice + y * dwords_per_line + x] = dwCubicInterpolate(y0, y1, y2, y3, t);
                    }
        // next go down, doing cubic interp along Y, on the main slices.
        for (int z = 0; z < size; z += zoom_factor)
            for (int x = 0; x < size; x++)
                for (int y = 0; y < size; y++)
                    if (y % zoom_factor) {
                        int base_y = (y / zoom_factor) * zoom_factor + size;
                        int base_z = z * dwords_per_slice;
                        DWORD y0 = d[((base_y - zoom_factor) % size) * dwords_per_line + base_z + x];
                        DWORD y1 = d[((base_y) % size) * dwords_per_line + base_z + x];
                        DWORD y2 = d[((base_y + zoom_factor) % size) * dwords_per_line + base_z + x];
                        DWORD y3 = d[((base_y + zoom_factor * 2) % size) * dwords_per_line + base_z + x];
                        float t = (y % zoom_factor) / (float)zoom_factor;
                        d[y * dwords_per_line + base_z + x] = dwCubicInterpolate(y0, y1, y2, y3, t);
                    }
        // next go through, doing cubic interp along Z, everywhere.
        for (int x = 0; x < size; x++)
            for (int y = 0; y < size; y++)
                for (int z = 0; z < size; z++)
                    if (z % zoom_factor) {
                        int base_y = y * dwords_per_line;
                        int base_z = (z / zoom_factor) * zoom_factor + size;
                        DWORD y0 = d[((base_z - zoom_factor) % size) * dwords_per_slice + base_y + x];
                        DWORD y1 = d[((base_z) % size) * dwords_per_slice + base_y + x];
                        DWORD y2 = d[((base_z + zoom_factor) % size) * dwords_per_slice + base_y + x];
                        DWORD y3 = d[((base_z + zoom_factor * 2) % size) * dwords_per_slice + base_y + x];
                        float t = (z % zoom_factor) / (float)zoom_factor;
                        d[z * dwords_per_slice + base_y + x] = dwCubicInterpolate(y0, y1, y2, y3, t);
                    }
    }

    TexInfo x;
    glGenTextures(1, &x.tex);
    glBindTexture(GL_TEXTURE_3D, x.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, size, size, size, 0, GL_BGRA, GL_UNSIGNED_BYTE, bits.data());
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);   // no mips on volume textures in DX9
    glBindTexture(GL_TEXTURE_3D, 0);
    x.name = szTexName;
    x.key = Lower(x.name);
    x.w = x.h = x.d = size;
    x.is3D = true;
    x.evictable = false;
    x.age = m_nPresetsLoadedTotal;
    m_textures.push_back(x);
    return true;
}

bool TextureManager::Init()
{
    m_rng ^= (unsigned)std::chrono::steady_clock::now().time_since_epoch().count();
    if (!m_rng) m_rng = 1;
    return AddNoiseTex("noise_lq", 256, 1) && AddNoiseTex("noise_lq_lite", 32, 1) &&
           AddNoiseTex("noise_mq", 256, 4) && AddNoiseTex("noise_hq", 256, 8) &&
           AddNoiseVol("noisevol_lq", 32, 1) && AddNoiseVol("noisevol_hq", 32, 4);
}

void TextureManager::Shutdown()
{
    for (auto &t : m_textures)
        if (t.tex && (t.evictable || t.name.compare(0, 5, "noise") == 0))
            glDeleteTextures(1, &t.tex);
    m_textures.clear();
}

// ------------------------------------------------------------------ folder index
static long long DirMTime(const std::string &dir)
{
    struct stat st;
    if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

static uint64_t Fnv(const std::string &s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

void TextureManager::BuildIndex(DirIndex &ix)
{
    ix.byLowerName.clear();
    ix.sortedLower.clear();
    ix.mtime = DirMTime(ix.dir);
    if (ix.mtime < 0) return;

    std::string cacheFile;
    if (!m_indexCacheDir.empty()) {
        char nm[40];
        snprintf(nm, sizeof(nm), "/texindex-%016llx.txt", (unsigned long long)Fnv(ix.dir));
        cacheFile = m_indexCacheDir + nm;
        std::ifstream f(cacheFile, std::ios::binary);
        std::string l1, l2;
        if (f && std::getline(f, l1) && std::getline(f, l2) && l1 == ix.dir && l2 == std::to_string(ix.mtime)) {
            std::string name;
            while (std::getline(f, name)) {
                if (name.empty()) continue;
                std::string lo = Lower(name);
                ix.byLowerName[lo] = name;
                ix.sortedLower.push_back(lo);
            }
            std::sort(ix.sortedLower.begin(), ix.sortedLower.end());
            return;
        }
    }

    // one readdir() pass; only image files are kept (preset folders can hold 100k+ presets)
    DIR *d = opendir(ix.dir.c_str());
    if (!d) return;
    std::vector<std::string> names;
    while (dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string name = e->d_name;
        std::string lo = Lower(name);
        if (!HasTexExt(lo)) continue;
        if (e->d_type == DT_DIR) continue;
        names.push_back(name);
        ix.byLowerName[lo] = name;
        ix.sortedLower.push_back(lo);
    }
    closedir(d);
    std::sort(ix.sortedLower.begin(), ix.sortedLower.end());
    if (!cacheFile.empty()) {
        std::string tmp = cacheFile + ".tmp";
        std::ofstream f(tmp, std::ios::binary);
        if (f) {
            f << ix.dir << "\n" << ix.mtime << "\n";
            for (auto &n : names) f << n << "\n";
            f.close();
            rename(tmp.c_str(), cacheFile.c_str());
        }
    }
}

TextureManager::DirIndex *TextureManager::Index(const std::string &dir)
{
    if (dir.empty()) return nullptr;
    auto it = m_indexes.find(dir);
    if (it != m_indexes.end()) {
        // re-validate cheaply (one stat) - a folder's mtime changes when files are added/removed
        if (DirMTime(dir) != it->second.mtime)
            BuildIndex(it->second);
        return &it->second;
    }
    DirIndex &ix = m_indexes[dir];
    ix.dir = dir;
    BuildIndex(ix);
    return &ix;
}

void TextureManager::SetTextureDirs(const std::vector<std::string> &dirs)
{
    std::lock_guard<std::recursive_mutex> lk(m_mx);
    m_texDirs.clear();
    for (auto d : dirs) {
        while (d.size() > 1 && d.back() == '/') d.pop_back();
        if (!d.empty()) m_texDirs.push_back(d);
    }
}

void TextureManager::SetPresetDir(const std::string &dir)
{
    std::lock_guard<std::recursive_mutex> lk(m_mx);
    std::string d = dir;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    m_presetDir = d;
}

size_t TextureManager::IndexedFileCount() const
{
    std::lock_guard<std::recursive_mutex> lk(const_cast<TextureManager *>(this)->m_mx);
    size_t n = 0;
    for (auto &kv : m_indexes) n += kv.second.sortedLower.size();
    return n;
}

bool TextureManager::PickRandom(const std::string &prefix, std::string &rootName)
{
    std::lock_guard<std::recursive_mutex> lk(m_mx);
    // gather the candidates (files whose name starts with 'prefix') from all texture folders
    std::string lp = Lower(prefix);
    struct Range { DirIndex *ix; size_t a, b; };
    std::vector<Range> ranges;
    size_t total = 0;
    for (auto &d : m_texDirs) {
        DirIndex *ix = Index(d);
        if (!ix || ix->sortedLower.empty()) continue;
        size_t a = 0, b = ix->sortedLower.size();
        if (!lp.empty()) {
            a = std::lower_bound(ix->sortedLower.begin(), ix->sortedLower.end(), lp) - ix->sortedLower.begin();
            std::string hi = lp;
            hi.back()++;   // first string past the prefix range
            b = std::lower_bound(ix->sortedLower.begin(), ix->sortedLower.end(), hi) - ix->sortedLower.begin();
        }
        if (b > a) {
            ranges.push_back({ix, a, b});
            total += b - a;
        }
    }
    if (total == 0) return false;
    size_t pick = Rand() % total;
    for (auto &r : ranges) {
        size_t n = r.b - r.a;
        if (pick < n) {
            const std::string &lo = r.ix->sortedLower[r.a + pick];
            std::string real = r.ix->byLowerName[lo];
            size_t dot = real.rfind('.');
            rootName = (dot == std::string::npos) ? real : real.substr(0, dot);
            return true;
        }
        pick -= n;
    }
    return false;
}

// ------------------------------------------------------------------ image loading
static bool LoadDDS(const std::string &path, std::vector<unsigned char> &rgba, int &w, int &h, std::string &err);

TexInfo *TextureManager::Find(const std::string &name)
{
    std::string key = Lower(name);
    for (auto &t : m_textures)
        if (t.key == key) return &t;
    return nullptr;
}

void TextureManager::RegisterExternal(const std::string &name, GLuint tex, int w, int h)
{
    UnregisterExternal(name);
    TexInfo x;
    x.name = name;
    x.key = Lower(name);
    x.tex = tex;
    x.w = w;
    x.h = h;
    x.evictable = false;
    m_textures.push_back(x);
}

void TextureManager::UnregisterExternal(const std::string &name)
{
    std::string key = Lower(name);
    for (size_t i = 0; i < m_textures.size(); i++)
        if (m_textures[i].key == key && !m_textures[i].evictable) {
            m_textures.erase(m_textures.begin() + i);
            return;
        }
}

bool TextureManager::EvictSomeTexture()
{
    // note: this won't evict a texture whose age is zero, or whose reported size is zero!
    int newest = 99999999, oldest = 0;
    bool found = false;
    for (auto &t : m_textures)
        if (t.evictable && t.bytes > 0 && t.age < m_nPresetsLoadedTotal - 1 && !m_pinned.count(t.tex)) {   // -1 keeps the blend-from preset's images
            newest = std::min(newest, t.age);
            oldest = std::max(oldest, t.age);
            found = true;
        }
    if (!found) return false;
    // find the "biggest" texture, but dilate things so that the newest textures
    // are HALF as big as the oldest textures, and thus, less likely to get booted.
    double biggest = 0;
    int bi = -1;
    for (size_t i = 0; i < m_textures.size(); i++) {
        auto &t = m_textures[i];
        if (t.evictable && t.bytes > 0 && t.age < m_nPresetsLoadedTotal - 1 && !m_pinned.count(t.tex)) {
            float size_mult = 1.0f + (oldest == newest ? 0.0f : (t.age - newest) / (float)(oldest - newest));
            double b = t.bytes * size_mult;
            if (b > biggest) { biggest = b; bi = (int)i; }
        }
    }
    if (bi < 0) return false;
    glDeleteTextures(1, &m_textures[bi].tex);
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        m_loadedPaths.erase(m_textures[bi].path);
    }
    m_textures.erase(m_textures.begin() + bi);
    return true;
}

static bool DecodeFile(const std::string &path, std::vector<unsigned char> &rgba, int &w, int &h, std::string &err)
{
    std::string lpath = Lower(path);
    if (lpath.size() > 4 && lpath.compare(lpath.size() - 4, 4, ".dds") == 0)
        return LoadDDS(path, rgba, w, h, err);
    int comp = 0;
    unsigned char *px = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (!px) {
        err = std::string("could not decode '") + path + "': " + stbi_failure_reason();
        return false;
    }
    rgba.assign(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    return true;
}

bool TextureManager::ResolvePath(const std::string &rootName, const std::string &presetDir, std::string &path)
{
    std::lock_guard<std::recursive_mutex> lk(m_mx);
    // for each extension, the texture folders first, then the preset folder
    std::string lroot = Lower(rootName);
    std::vector<std::string> dirs = m_texDirs;
    std::string pd = presetDir.empty() ? m_presetDir : presetDir;
    if (!pd.empty()) dirs.push_back(pd);
    for (const char *ext : kTexExts) {
        std::string want = lroot + "." + ext;
        for (auto &d : dirs) {
            DirIndex *ix = Index(d);
            if (!ix) continue;
            auto it = ix->byLowerName.find(want);
            if (it != ix->byLowerName.end()) {
                path = d + "/" + it->second;
                return true;
            }
        }
    }
    return false;
}

static GLuint UploadRGBA(const std::vector<unsigned char> &rgba, int w, int h)
{
    GLint maxSize = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (w > maxSize || h > maxSize) return 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // row 0 is the top of the image, as in Direct3D (the engine stores all textures that way)
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);   // D3DX_DEFAULT: a full mip chain
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

void TextureManager::StoreDecoded(const std::string &key, Decoded &&d)
{
    std::lock_guard<std::recursive_mutex> lk(m_mx);
    d.age = ++m_decodedAge;
    m_decodedBytes += d.bytes;
    auto old = m_decoded.find(key);
    if (old != m_decoded.end()) {
        m_decodedBytes -= old->second.bytes;
        if (old->second.tex) glDeleteTextures(1, &old->second.tex);
        m_decoded.erase(old);
    }
    m_decoded[key] = std::move(d);
    // keep the waiting pictures within 256 MB (oldest first)
    while (m_decodedBytes > 256u * 1024u * 1024u && m_decoded.size() > 1) {
        auto oldest = m_decoded.begin();
        for (auto i = m_decoded.begin(); i != m_decoded.end(); ++i)
            if (i->second.age < oldest->second.age) oldest = i;
        m_decodedBytes -= oldest->second.bytes;
        if (oldest->second.tex) glDeleteTextures(1, &oldest->second.tex);
        m_decoded.erase(oldest);
    }
}

void TextureManager::Predecode(const std::string &rootName, const std::string &presetDir, bool upload)
{
    std::string path;
    if (!ResolvePath(rootName, presetDir, path)) return;
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        if (m_loadedPaths.count(path) || m_decoded.count(path)) return;
    }
    Decoded d;
    std::string err;
    if (!DecodeFile(path, d.rgba, d.w, d.h, err) || d.w <= 0 || d.h <= 0) return;
    d.bytes = d.rgba.size();
    if (upload) {
        d.tex = UploadRGBA(d.rgba, d.w, d.h);
        if (!d.tex) return;
        d.rgba.clear();
        d.rgba.shrink_to_fit();
        d.bytes = (size_t)d.w * d.h * 4 * 4 / 3;
    }
    StoreDecoded(path, std::move(d));
}

void TextureManager::PreloadImage(const std::string &path, bool upload)
{
    std::string key = "img:" + path;
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        if (m_decoded.count(key)) return;
    }
    Decoded d;
    std::string err;
    if (!DecodeFile(path, d.rgba, d.w, d.h, err) || d.w <= 0 || d.h <= 0) return;
    d.bytes = d.rgba.size();
    if (upload) {
        d.tex = UploadRGBA(d.rgba, d.w, d.h);
        if (!d.tex) return;
        d.rgba.clear();
        d.rgba.shrink_to_fit();
    }
    StoreDecoded(key, std::move(d));
}

GLuint TextureManager::TakeImage(const std::string &path, int &w, int &h)
{
    Decoded d;
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        auto it = m_decoded.find("img:" + path);
        if (it == m_decoded.end()) return 0;
        d = std::move(it->second);
        m_decodedBytes -= d.bytes;
        m_decoded.erase(it);
    }
    w = d.w;
    h = d.h;
    if (d.tex) return d.tex;
    return UploadRGBA(d.rgba, d.w, d.h);
}

GLuint TextureManager::LoadImageTexture(const std::string &path, int &w, int &h, std::string &err)
{
    std::vector<unsigned char> rgba;
    if (!DecodeFile(path, rgba, w, h, err) || w <= 0 || h <= 0) return 0;
    GLint maxSize = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (w > maxSize || h > maxSize) {
        err = "picture '" + path + "' is too large";
        return 0;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

void TextureManager::WarmIndex(const std::string &presetDir)
{
    std::vector<std::string> dirs;
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        dirs = m_texDirs;
        std::string pd = presetDir.empty() ? m_presetDir : presetDir;
        if (!pd.empty()) dirs.push_back(pd);
    }
    for (const std::string &d : dirs) {
        long long mt = DirMTime(d);
        {
            std::lock_guard<std::recursive_mutex> lk(m_mx);
            auto it = m_indexes.find(d);
            if (it != m_indexes.end() && it->second.mtime == mt) continue;
        }
        DirIndex ix;                // built without the lock (a folder of 100k+ presets takes seconds)
        ix.dir = d;
        BuildIndex(ix);
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        m_indexes[d] = std::move(ix);
    }
}

TexInfo *TextureManager::Acquire(const std::string &rootName, std::string &err, const std::string &presetDir,
                                 const std::string *knownPath)
{
    if (TexInfo *t = Find(rootName)) {
        t->age = m_nPresetsLoadedTotal;   // bump its age down to zero (for cache mgmt)
        return t;
    }

    // keep within the cache limits
    while (true) {
        int n = 0;
        size_t bytes = 0;
        for (auto &t : m_textures)
            if (t.evictable && t.tex) { n++; bytes += t.bytes; }
        if (n < m_nMaxImages && bytes < m_nMaxBytes) break;
        if (!EvictSomeTexture()) break;
    }

    std::string lroot = Lower(rootName);
    std::string path;
    if (knownPath && !knownPath->empty()) {
        path = *knownPath;
    } else if (knownPath) {
        // the worker looked already and found nothing
        err = "could not find texture '" + rootName + "' (jpg|png|dds|etc.)";
        return nullptr;
    } else if (!ResolvePath(rootName, presetDir, path)) {
        err = "could not find texture '" + rootName + "' (jpg|png|dds|etc.)";
        return nullptr;
    }

    std::vector<unsigned char> rgba;
    int w = 0, h = 0;
    bool ok = false;
    GLuint ready = 0;
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        auto it = m_decoded.find(path);
        if (it != m_decoded.end()) {
            rgba = std::move(it->second.rgba);
            w = it->second.w;
            h = it->second.h;
            ready = it->second.tex;
            m_decodedBytes -= it->second.bytes;
            m_decoded.erase(it);
            ok = true;
        }
    }
    if (ready) {
        TexInfo x;
        x.tex = ready;
        x.name = rootName;
        x.key = lroot;
        x.w = w;
        x.h = h;
        x.evictable = true;
        x.age = m_nPresetsLoadedTotal;
        x.bytes = (size_t)w * h * 4 * 4 / 3 + 16384;
        x.path = path;
        {
            std::lock_guard<std::recursive_mutex> lk(m_mx);
            m_loadedPaths.insert(path);
        }
        m_textures.push_back(x);
        return &m_textures.back();
    }
    if (!ok) {
        ok = DecodeFile(path, rgba, w, h, err);
        if (!ok) err = std::string("could not decode texture '") + rootName + "'";
    }
    if (!ok || w <= 0 || h <= 0) return nullptr;

    GLint maxSize = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (w > maxSize || h > maxSize) {
        err = "texture '" + rootName + "' is too large";
        return nullptr;
    }
    TexInfo x;
    glGenTextures(1, &x.tex);
    glBindTexture(GL_TEXTURE_2D, x.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // row 0 is the top of the image, as in Direct3D (the engine stores all textures that way)
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);   // D3DX_DEFAULT: a full mip chain
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    x.name = rootName;
    x.key = lroot;
    x.w = w;
    x.h = h;
    x.evictable = true;
    x.age = m_nPresetsLoadedTotal;
    x.bytes = (size_t)w * h * 4 * 4 / 3 + 16384;
    x.path = path;
    {
        std::lock_guard<std::recursive_mutex> lk(m_mx);
        m_loadedPaths.insert(path);
    }
    m_textures.push_back(x);
    return &m_textures.back();
}

// ------------------------------------------------------------------ DDS
static void DecodeColorBlock(const unsigned char *b, unsigned char out[16][4], bool dxt1)
{
    unsigned c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
    unsigned char pal[4][4];
    auto expand = [](unsigned c, unsigned char *o) {
        o[0] = (unsigned char)(((c >> 11) & 31) * 255 / 31);
        o[1] = (unsigned char)(((c >> 5) & 63) * 255 / 63);
        o[2] = (unsigned char)((c & 31) * 255 / 31);
        o[3] = 255;
    };
    expand(c0, pal[0]);
    expand(c1, pal[1]);
    if (c0 > c1 || !dxt1) {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (unsigned char)((2 * pal[0][k] + pal[1][k]) / 3);
            pal[3][k] = (unsigned char)((pal[0][k] + 2 * pal[1][k]) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (unsigned char)((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    unsigned bits = b[4] | (b[5] << 8) | (b[6] << 16) | ((unsigned)b[7] << 24);
    for (int i = 0; i < 16; i++) {
        memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
    }
}

static bool LoadDDS(const std::string &path, std::vector<unsigned char> &rgba, int &w, int &h, std::string &err)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string d = ss.str();
    if (d.size() < 128 || d.compare(0, 4, "DDS ") != 0) {
        err = "not a DDS file";
        return false;
    }
    auto U32 = [&](size_t o) -> uint32_t {
        return (uint32_t)(unsigned char)d[o] | ((uint32_t)(unsigned char)d[o + 1] << 8) |
               ((uint32_t)(unsigned char)d[o + 2] << 16) | ((uint32_t)(unsigned char)d[o + 3] << 24);
    };
    h = (int)U32(12);
    w = (int)U32(16);
    uint32_t pfFlags = U32(80), fourCC = U32(84), bpp = U32(88);
    uint32_t rM = U32(92), gM = U32(96), bM = U32(100), aM = U32(104);
    size_t off = 128;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
        err = "bad DDS size";
        return false;
    }
    rgba.assign((size_t)w * h * 4, 255);
    if (pfFlags & 0x4) {   // DDPF_FOURCC
        int kind;
        if (fourCC == 0x31545844) kind = 1;        // DXT1
        else if (fourCC == 0x33545844 || fourCC == 0x32545844) kind = 3;   // DXT3 / DXT2
        else if (fourCC == 0x35545844 || fourCC == 0x34545844) kind = 5;   // DXT5 / DXT4
        else { err = "unsupported DDS format"; return false; }
        int bw = (w + 3) / 4, bh = (h + 3) / 4;
        size_t blockSize = (kind == 1) ? 8 : 16;
        if (d.size() < off + (size_t)bw * bh * blockSize) { err = "truncated DDS"; return false; }
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                const unsigned char *b = (const unsigned char *)d.data() + off + ((size_t)by * bw + bx) * blockSize;
                unsigned char px[16][4];
                unsigned char alpha[16];
                for (int i = 0; i < 16; i++) alpha[i] = 255;
                if (kind == 3) {
                    for (int i = 0; i < 16; i++) {
                        int v = (b[i / 2] >> ((i & 1) * 4)) & 15;
                        alpha[i] = (unsigned char)(v * 17);
                    }
                    b += 8;
                } else if (kind == 5) {
                    unsigned a0 = b[0], a1 = b[1];
                    unsigned char ap[8];
                    ap[0] = (unsigned char)a0;
                    ap[1] = (unsigned char)a1;
                    if (a0 > a1) for (int i = 1; i < 7; i++) ap[i + 1] = (unsigned char)(((7 - i) * a0 + i * a1) / 7);
                    else {
                        for (int i = 1; i < 5; i++) ap[i + 1] = (unsigned char)(((5 - i) * a0 + i * a1) / 5);
                        ap[6] = 0;
                        ap[7] = 255;
                    }
                    uint64_t bits = 0;
                    for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
                    for (int i = 0; i < 16; i++) alpha[i] = ap[(bits >> (3 * i)) & 7];
                    b += 8;
                }
                DecodeColorBlock(b, px, kind == 1);
                for (int i = 0; i < 16; i++) {
                    int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                    if (x >= w || y >= h) continue;
                    unsigned char *o = &rgba[((size_t)y * w + x) * 4];
                    o[0] = px[i][0];
                    o[1] = px[i][1];
                    o[2] = px[i][2];
                    o[3] = (kind == 1) ? px[i][3] : alpha[i];
                }
            }
        return true;
    }
    // uncompressed RGB(A) / luminance
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) { err = "unsupported DDS format"; return false; }
    size_t bytesPP = bpp / 8;
    if (d.size() < off + (size_t)w * h * bytesPP) { err = "truncated DDS"; return false; }
    auto chan = [](uint32_t v, uint32_t mask) -> unsigned char {
        if (!mask) return 255;
        int shift = 0;
        while (!((mask >> shift) & 1)) shift++;
        uint32_t m = mask >> shift;
        return (unsigned char)(((v >> shift) & m) * 255 / m);
    };
    bool lum = (pfFlags & 0x20000) != 0;   // DDPF_LUMINANCE
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const unsigned char *p = (const unsigned char *)d.data() + off + ((size_t)y * w + x) * bytesPP;
            uint32_t v = 0;
            for (size_t k = 0; k < bytesPP; k++) v |= (uint32_t)p[k] << (8 * k);
            unsigned char *o = &rgba[((size_t)y * w + x) * 4];
            if (lum) {
                o[0] = o[1] = o[2] = chan(v, rM ? rM : 0xff);
                o[3] = (pfFlags & 0x1) ? chan(v, aM) : 255;
            } else {
                o[0] = chan(v, rM);
                o[1] = chan(v, gM);
                o[2] = chan(v, bM);
                o[3] = (pfFlags & 0x1) ? chan(v, aM) : 255;
            }
        }
    return true;
}

} // namespace md3
