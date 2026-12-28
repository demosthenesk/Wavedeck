/*
  Wavedeck MilkDrop 3 engine - textures for pixel-shader presets.

  Ported from vis_milk2/plugin.cpp of the MilkDrop 3 sources (AddNoiseTex, AddNoiseVol,
  dwCubicInterpolate, PickRandomTexture, EvictSomeTexture and the texture part of
  CShaderParams::CacheParams).  Original code: Copyright 2005-2013 Nullsoft, Inc.; MilkDrop 3
  changes Copyright 2018 Maxim Volskiy and contributors.  BSD 3-clause licence (see LICENSE).

  Changes for Wavedeck: images are decoded with stb_image (jpg/png/tga/bmp/gif) and a small
  DDS reader of our own instead of D3DX; every texture folder is indexed once (and the index is
  cached on disk), so lookups and the rand00..rand15 picks stay fast with thousands of files;
  file names match case-insensitively, as they do on Windows.
*/
#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include "gl.h"

namespace md3 {

struct TexInfo {
    std::string name;        // root name ("clouds", "noise_hq", "blur1", ...), as requested
    std::string key;         // lower-case name used for matching
    GLuint tex = 0;
    int w = 0, h = 0, d = 1;
    bool is3D = false;
    bool evictable = false;
    int age = 0;
    size_t bytes = 0;
    std::string path;        // file it came from
};

class TextureManager
{
public:
    bool Init();             // creates the noise textures (needs a GL context)
    void Shutdown();

    // folders searched for "textures\<name>.<ext>" (in order).  rand00..15 picks come from these.
    void SetTextureDirs(const std::vector<std::string> &dirs);
    void SetPresetDir(const std::string &dir);   // also searched, after the texture folders
    void SetIndexCacheDir(const std::string &dir) { m_indexCacheDir = dir; }

    // finds a loaded texture by name (case-insensitive)
    TexInfo *Find(const std::string &name);
    // finds or loads a texture from disk; nullptr (and err) if it can't be found / decoded
    TexInfo *Acquire(const std::string &rootName, std::string &err, const std::string &presetDir = std::string(),
                     const std::string *knownPath = nullptr);
    // builds (or re-validates) the file index of the texture folders and of presetDir without holding
    // the lock while reading the folder (the worker calls this, so the render thread never waits)
    void WarmIndex(const std::string &presetDir);
    bool Resolve(const std::string &rootName, const std::string &presetDir, std::string &path)
    {
        return ResolvePath(rootName, presetDir, path);
    }
    // decodes a texture file ahead of time (any thread), so Acquire() only uploads it
    // upload = true: the calling thread has a GL context shared with the render context (the
    // worker), so the texture is created there too and Acquire() just adopts it
    void Predecode(const std::string &rootName, const std::string &presetDir, bool upload = false);
    // the same for a sprite picture (by full path); TakeImage() hands it over (0 if not ready)
    void PreloadImage(const std::string &path, bool upload);
    GLuint TakeImage(const std::string &path, int &w, int &h);
    // loads a picture file (sprites); returns 0 and err on failure
    GLuint LoadImageTexture(const std::string &path, int &w, int &h, std::string &err);
    // registers an engine-owned texture (blur targets) so texsize_ lookups find it
    void RegisterExternal(const std::string &name, GLuint tex, int w, int h);
    void UnregisterExternal(const std::string &name);
    // PickRandomTexture(): a random file from the texture folders whose name starts with prefix;
    // returns its root name (no extension)
    bool PickRandom(const std::string &prefix, std::string &rootName);

    void OnPresetLoaded() { m_nPresetsLoadedTotal++; }
    int PresetsLoaded() const { return m_nPresetsLoadedTotal; }

    size_t IndexedFileCount() const;

    // textures bound by the shaders on screen (current and blend-from / double preset): never evicted
    void SetPinned(std::unordered_set<GLuint> p) { m_pinned = std::move(p); }

private:
    struct DirIndex {
        std::string dir;
        long long mtime = -1;
        std::unordered_map<std::string, std::string> byLowerName;   // "clouds.jpg" -> "Clouds.JPG"
        std::vector<std::string> sortedLower;                       // all lower-case names, sorted
        std::unordered_map<std::string, std::string> lowerToReal;
    };
    DirIndex *Index(const std::string &dir);
    void BuildIndex(DirIndex &ix);
    bool EvictSomeTexture();
    std::unordered_set<GLuint> m_pinned;
    bool AddNoiseTex(const char *name, int size, int zoom_factor);
    bool AddNoiseVol(const char *name, int size, int zoom_factor);

    bool ResolvePath(const std::string &rootName, const std::string &presetDir, std::string &path);
    struct Decoded { std::vector<unsigned char> rgba; int w = 0, h = 0; unsigned age = 0; GLuint tex = 0; size_t bytes = 0; };
    void StoreDecoded(const std::string &key, Decoded &&d);
    std::unordered_map<std::string, Decoded> m_decoded;     // by file path
    std::unordered_set<std::string> m_loadedPaths;           // files already uploaded
    size_t m_decodedBytes = 0;
    unsigned m_decodedAge = 0;
    std::recursive_mutex m_mx;   // index, folders and the decoded cache are shared with the worker

    std::vector<TexInfo> m_textures;
    std::vector<std::string> m_texDirs;
    std::string m_presetDir;
    std::string m_indexCacheDir;
    std::unordered_map<std::string, DirIndex> m_indexes;
    int m_nPresetsLoadedTotal = 0;
    int m_nMaxImages = 48;
    size_t m_nMaxBytes = 512u * 1024u * 1024u;
    unsigned m_rng = 0x2545F491u;
    unsigned Rand();
};

} // namespace md3
