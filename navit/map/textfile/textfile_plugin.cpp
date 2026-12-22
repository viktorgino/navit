#include <QObject>

#include "NavitMapPlugin.h"
#include "core/c_map_driver.h"

extern "C" struct map_priv *map_new_textfile(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl);

class TextfileMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "textfile.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    MapOpenResult open(const MapOptions &options) override {
        return open_c_map(map_new_textfile, CMapValues::Text, options);
    }
};

#include "textfile_plugin.moc"
