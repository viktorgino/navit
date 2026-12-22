#include <QObject>

#include "NavitMapPlugin.h"
#include "core/c_map_driver.h"

extern "C" struct map_priv *map_new_binfile(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl);

class BinfileMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "binfile.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    MapOpenResult open(const MapOptions &options) override {
        return open_c_map(map_new_binfile, CMapValues::Binary, options);
    }
};

#include "binfile_plugin.moc"
