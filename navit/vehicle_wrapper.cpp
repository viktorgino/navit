#include "vehicle.h"
#include "vehicle_wrapper.h"

int vehicle_get_attr(VehicleHandle v, enum attr_type type, struct attr *attr, struct attr_iter *iter) {
    Q_UNUSED(iter);
    Vehicle *vehicle = static_cast<Vehicle *>(v);
    if (!vehicle || !attr) return 0;

    attr->type = type;
    switch (type) {
        case attr_position_valid:
            attr->u.num = vehicle->isPositionValid() ? attr_position_valid_valid : attr_position_valid_invalid;
            break;
        case attr_position_speed:
            attr->u.numd = vehicle->getSpeedPtr();
            break;
        case attr_position_direction:
            attr->u.numd = vehicle->getDirectionPtr();
            break;
        case attr_position_time_iso8601:
            attr->u.str = vehicle->getIso8601TimePtr();
            break;
        case attr_position_coord_geo:
            attr->u.coord_geo = vehicle->getPositionPtr();
            break;
        case attr_position_fix_type:
            attr->u.num = vehicle->getFixType();
            break;
        case attr_lag:
            attr->u.num = vehicle->getLag();
            break;

        default:
            return 0;
    }
    return 1;
}