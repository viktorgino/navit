#include <QObject>

#include "NavitMapPlugin.h"

extern "C" struct map_priv *map_new_binfile(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl);

class BinfileMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "binfile.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    struct map_priv *create(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl) override {
        return map_new_binfile(meth, attrs, cbl);
    }
};

#include "binfile_plugin.moc"
