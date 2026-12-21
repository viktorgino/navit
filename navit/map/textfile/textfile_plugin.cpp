#include <QObject>

#include "NavitMapPlugin.h"

extern "C" struct map_priv *map_new_textfile(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl);

class TextfileMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "textfile.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    struct map_priv *create(struct map_methods *meth, struct attr **attrs, struct callback_list *cbl) override {
        return map_new_textfile(meth, attrs, cbl);
    }
};

#include "textfile_plugin.moc"
