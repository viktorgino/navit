# Pictures of places

The pictures on the pins, and `places.json`, the table that says which kind of place has which picture and colour. The
map with all of its layouts, both renderers, the search, the lists and the cards use this table. It is compiled into the
program.

## Origin

All pictures except the ones that begin with `navit_` are from [Pinhead](https://pinhead.ink), at commit
`492a9fefac4d579f9e34a42b2d7a22e973ad4eee` of <https://github.com/waysidemapping/pinhead>. They are in the public domain
(CC0 1.0), see `LICENSE.txt`. They were copied without changes by `scripts/import_place_icons.py`, which also has the
checksum of that version.

`navit_traffic_lights.svg`, `navit_roundabout.svg`, `navit_motorway_exit.svg` and `navit_ruins.svg` were drawn for Navit
and have its licence. They have the same form: a grid of 15 x 15, and a single path that is 1 wide or more.

## Another picture or another kind of place

1. Change the row in `places.json`. The name of a picture is the one in the folder `icons` of Pinhead. `group` is one of
   the `colors`, and `small` is for things at the road that can be close together. `rank` says who gets
   the place if there isn't enough space for all: `important` for landmarks and for what drivers need, `minor` for
   benches and the like, and nothing for all others.
2. Run `python3 scripts/import_place_icons.py <folder with Pinhead>`. It copies what is missing and says what isn't
   needed any more.
3. Look at it: `NAVIT_TEST_SCREENSHOTS=<folder> test_place_pins sheet` saves a picture with all pins.

The map calls a place by its item type, these are in `kinds`. The search knows its tag of OpenStreetMap, these are in
`tags`. If somebody knows both the pin is the one of the type, so that it looks like the one on the map.

- A text instead of a row means "the same as this one": `"shop=tea": "poi_cafe"`. It can be a type or a tag.
- `shop=*` is for all shops that have no row of their own, and `*` for all other places. So nothing is without a picture,
  but look at new tags from time to time: a general picture says less.
- The names of the groups and pictures are only for this table. Colour alone never says what something is.

A new kind also has to be in the layouts in `navit/config`, with the order at which it appears. All of them use the same
steps, which begin with what drivers need: petrol and hospitals at 12, stations and landmarks at 13, car parks, hotels and
churches at 14, cafés and supermarkets at 15, other shops, bus stops and traffic lights at 16, benches at 17. The layouts
Car, Car-dark and Bike already have the car parks at 12 and the churches at 13, so that there is something in the
country. Its name can't appear before its pin.

A kind of place that has no picture on purpose is in `without_picture`, the map only shows its name. The test
`test_place_pins` finds the ones that were forgotten.
