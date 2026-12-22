--[[
	Makes the vector tiles for Navit with Tilemaker, see README.md

	The types of the items are chosen like in Navit's maptool, on which this is based (navit/maptool/osm.c).
	Copyright 2005 - 2026 Navit Team
	This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
	License version 2 as published by the Free Software Foundation.
]]--

-- The folder with the tables. Tilemaker has to be started in it, or the variable has to be set.
local folder = os.getenv("NAVIT_PMTILES_PROFILE") or "."

-- Areas that are smaller than this at a zoom are left out there, in pixels of the screen
local MIN_AREA = 3
local MIN_BUILDING = tonumber(os.getenv("NAVIT_PMTILES_MIN_BUILDING") or 2)
-- A whole country has so many small fields that they are only noise on the map
local OVERVIEW = 8
local MIN_AREA_OVERVIEW = 6
local MAX_ZOOM = 14
-- Navit uses the next one for the zooms between these. Tiles for each zoom would nearly double the size of the map.
-- They have to be the same as in make_config.py.
local LEVELS = { 14, 12, 10, 8, 6, 4, 2, 0 }

local LAYERS = {
	street = "street", ramp = "street", highway = "street", roundabout = "street", living = "street",
	footway = "street", cycleway = "street", bridleway = "street", path = "street", steps = "street",
	track = "street", hiking = "street", bus = "street",
}

-- The first zoom and the first zoom with a name for each type
local types = {}
for line in io.lines(folder .. "/zooms.txt") do
	local name, kind, zoom, name_zoom = line:match("^([%w_]+) (%w+) (%d+) (%S+)$")
	if name then
		local layer = kind == "point" and "poi" or kind
		if kind == "line" then
			local first = name:match("^[^_]+")
			layer = first == "water" and "waterway" or LAYERS[first] or "line"
		elseif name == "poly_building" then
			layer = "building"
		elseif name:find("^poly_water") or name == "poly_reservoir" or name == "poly_basin" then
			layer = "water"
		elseif name:find("_label") then
			layer = "place"
		elseif name == "house_number" then
			layer = "housenumber"
		end
		types[name] = { name = name, kind = kind, layer = layer, zoom = tonumber(zoom), name_zoom = tonumber(name_zoom) }
	end
end

-- A list of rules for each key. The other tags of a rule are only looked at if there is this one.
local rules = { n = {}, w = {}, p = {} }
local function add_rule(list, tags, item_type)
	local rule = { tags = tags, type = types[item_type] }
	if not list[tags[1].key] then list[tags[1].key] = {} end
	table.insert(list[tags[1].key], rule)
end
for line in io.lines(folder .. "/rules.txt") do
	local what, condition, item_type = line:match("^([nw?]) (%S+)%s+(%S+)$")
	-- A rule for a type that no layout shows still counts, so that there isn't something else instead
	if what then
		local tags = {}
		for key, value in condition:gmatch("([^,=]+)=([^,]+)") do
			table.insert(tags, { key = key, value = value, any = value == "*" })
		end
		if what == "w" then
			add_rule(rules.w, tags, item_type)
		else
			add_rule(rules.n, tags, item_type)
			if what == "?" then add_rule(rules.p, tags, item_type) end
		end
	end
end

local function keys_of(...)
	local found, ret = {}, {}
	for _, list in ipairs({ ... }) do
		for key in pairs(list) do
			if not found[key] then table.insert(ret, key) end
			found[key] = true
		end
	end
	return ret
end
node_keys = keys_of(rules.n)
way_keys = keys_of(rules.w, rules.p)

local function find(key)
	local value = Find(key)
	if value == "yes" or value == "true" then return "1" end
	if value == "no" or value == "false" then return "0" end
	return (value:gsub("%s", "_"))
end

-- The types of the rules that fit best
local function matches(list)
	local values, best, ret = {}, 0, {}
	local function value_of(key)
		if values[key] == nil then values[key] = find(key) end
		return values[key]
	end
	for key, candidates in pairs(list) do
		if value_of(key) ~= "" and not (key == "building" and value_of(key) == "0") then
			for _, rule in ipairs(candidates) do
				local score = 0
				for _, tag in ipairs(rule.tags) do
					local value = value_of(tag.key)
					if value == "" or not (tag.any or value == tag.value) then
						score = -1
						break
					end
					score = score + (tag.any and 2 or 4)
				end
				if score > best then
					best = score
					ret = {}
				end
				if score > 0 and score == best and rule.type then ret[rule.type.name] = rule.type end
			end
		end
	end
	return ret
end

local function text(key, value)
	if value ~= "" then Attribute(key, value) end
end

-- The layer of Tilemaker for a level. All of them are written into the same layer of the map.
local function layer_at(item, level)
	return level == MAX_ZOOM and item.layer or item.layer .. level
end

-- Lengths are in meters, other units have to be written behind the number
local function meters(value)
	local number, unit = value:match("^%s*([%d.]+)%s*(%a*)")
	number = tonumber(number)
	if not number or number <= 0 then return nil end
	if unit == "ft" or value:find("'") then number = number * 0.3048 end
	return number
end

local function write_name(item, level)
	if item.name_zoom and level >= item.name_zoom then text("name", Find("name")) end
end

-- Whether an area is large enough for a level. One pixel is a unit of the map at zoom 14, which is 0.62 m in Wales.
local function is_visible(size, level, building)
	if level == MAX_ZOOM then return true end
	local pixels = math.sqrt(size) * 1.6 / 2 ^ (MAX_ZOOM - level)
	return pixels >= (building and MIN_BUILDING or level <= OVERVIEW and MIN_AREA_OVERVIEW or MIN_AREA)
end

local function write_street(level)
	if level >= 10 then text("ref", Find("ref")) end
	if level < MAX_ZOOM then return end
	local oneway, junction = find("oneway"), Find("junction")
	if oneway == "1" then
		AttributeNumeric("oneway", 1)
	elseif oneway == "-1" then
		AttributeNumeric("oneway", -1)
	end
	if junction == "roundabout" or junction == "circular" then AttributeBoolean("roundabout", true) end
	if find("toll") == "1" then AttributeBoolean("toll", true) end
	local lanes = tonumber(Find("lanes"))
	if lanes and lanes >= 1 and lanes < 20 then AttributeNumeric("lanes", math.floor(lanes)) end
end

-- What is above or below other things
local function write_height(level)
	-- it is drawn in another way at all levels
	if find("tunnel") == "1" then AttributeBoolean("tunnel", true) end
	if level < MAX_ZOOM then return end
	local bridge = find("bridge")
	if bridge ~= "" and bridge ~= "0" then AttributeBoolean("bridge", true) end
	local layer = tonumber(Find("layer"))
	if layer and layer ~= 0 and layer > -20 and layer < 20 then AttributeNumeric("layer", layer) end
end

local function write_building()
	local height, min_height = meters(Find("height")), meters(Find("min_height"))
	local levels, min_level = tonumber(Find("building:levels")), tonumber(Find("building:min_level"))
	if height then AttributeNumeric("height", math.floor(height * 10 + 0.5) / 10) end
	if min_height then AttributeNumeric("min_height", math.floor(min_height * 10 + 0.5) / 10) end
	if levels and levels > 0 and levels < 300 then AttributeNumeric("levels", levels) end
	if min_level and min_level > 0 and min_level < 300 then AttributeNumeric("min_level", min_level) end
end

local function write_point(item, add_layer)
	for _, level in ipairs(LEVELS) do
		if level < item.zoom then break end
		add_layer(layer_at(item, level))
		Attribute("type", item.name)
		if item.name == "house_number" then
			text("housenumber", Find("addr:housenumber"))
			-- Navit shows it instead of the number
			text("name", Find("name"))
		else
			write_name(item, level)
		end
	end
end

-- maptool puts the number of inhabitants into the type of a town
local function town_type(item)
	local kind = item.name:match("^(%a+_label)")
	local population = tonumber(Find("population"))
	if item.layer ~= "place" or not kind or not population then return item end
	local step = "0e0"
	for digits = 0, 7 do
		for _, first in ipairs({ 1, 2, 5 }) do
			local limit = first * 10 ^ digits
			if population >= limit and limit <= 1e7 then step = first .. "e" .. digits end
		end
	end
	return types[kind .. "_" .. step] or item
end

function node_function()
	for _, item in pairs(matches(rules.n)) do
		write_point(town_type(item), function(layer) Layer(layer, false) end)
	end
end

function way_function()
	local closed = IsClosed()
	for _, item in pairs(matches(rules.w)) do
		if item.kind == "line" then
			for _, level in ipairs(LEVELS) do
				if level < item.zoom then break end
				Layer(layer_at(item, level), false)
				Attribute("type", item.name)
				write_name(item, level)
				if item.layer == "street" then write_street(level) end
				write_height(level)
			end
		elseif item.kind == "area" and closed then
			local building = item.name == "poly_building"
			local size = Area()
			for _, level in ipairs(LEVELS) do
				if level < item.zoom or not is_visible(size, level, building) then break end
				Layer(layer_at(item, level), true)
				Attribute("type", item.name)
				if not building then
					write_name(item, level)
				elseif level == MAX_ZOOM then
					write_building()
				end
			end
		end
	end
	if closed then
		for _, item in pairs(matches(rules.p)) do
			if item.kind == "point" then
				write_point(item, function(layer) LayerAsCentroid(layer) end)
			end
		end
	end
end

-- The sea comes from a file with areas
function attribute_function(attributes, layer)
	return { type = "poly_water_tiled" }
end
