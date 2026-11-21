#ifndef CK_BROWSER_ZOOM_STORE_H
#define CK_BROWSER_ZOOM_STORE_H

#include <cstddef>
#include <map>
#include <string>

class ZoomStore {
public:
    explicit ZoomStore(const std::string &storage_path = "");

    static std::string defaultStoragePath();
    static std::string normalizeHost(const std::string &host);

    void load();
    bool save() const;

    bool getZoom(const std::string &host, double *out_level) const;
    void setZoom(const std::string &host, double level);
    void clearAll();
    size_t count() const { return levels_.size(); }

private:
    std::string storage_path_;
    std::map<std::string, double> levels_;
};

ZoomStore &ck_browser_zoom_store();

#endif // CK_BROWSER_ZOOM_STORE_H
