# The time module's tables for tools/move_bodies.py (DESIGN 570/571)
# Moved although code that stays in a header calls them: the readers of
# text and files (cron, POSIX TZ, TZif, periods, layouts), the writers of
# text, the loading of zones and the rule's lookups past the table: work
# done once per call, where a call costs nothing next to it. Kept: the
# lookups of a datetime's fields and arithmetic (ZoneData::type_at,
# instants_of, datetime::_remainder), called per element. local_data and
# embedded_zones hold a function-local static: one per process, in the library.
FORCE_MOVE = {
    "sgcl/time/calendar.h": ("calendar_of",),
    "sgcl/time/cron.h": ("month_day_matches", "weekday_matches", "nearest_weekday", "time_of_day_from", "next_wall",
                         "next_instant", "next", "read", "_skip", "_name", "_value", "_range", "_field", "_day_field",
                         "_weekday_field"),
    "sgcl/time/date.h": ("to_string",),
    "sgcl/time/datetime.h": ("put_digits", "to_string"),
    "sgcl/time/detail/files.h": ("read_small_file",),
    "sgcl/time/detail/posix_rule.h": ("read", "_name", "_number", "_offset", "_date", "posix_day", "year_of"),
    "sgcl/time/detail/tzif.h": ("read", "_header", "_block"),
    "sgcl/time/detail/win_zone.h": ("offset_name", "posix_offset", "rule_of", "key_of", "local_zone"),
    "sgcl/time/detail/windows_zones.h": ("iana_of_windows",),
    "sgcl/time/layout.h": ("fill_date", "write_pattern", "_write", "moment_of", "fail",
                           "number", "number_between", "name", "word", "read_fraction", "read_number", "read_pattern",
                           "date_of_fields"),
    "sgcl/time/localized.h": ("calendar_record", "calendar_of", "put", "put_number", "week_of_year", "to_string", "zone_city",
                              "from_skeleton", "from_pattern", "format"),
    "sgcl/time/period.h": ("read", "_number", "to_string"),
    "sgcl/time/tzdata.h": ("find", "load"),
    "sgcl/time/zone.h": ("rule_next", "rule_previous", "next_change", "previous_change", "find_or_add_type",
                         "build_zone", "offset_text", "make_fixed_zone", "registry", "quarter_zones", "fixed_zone",
                         "zone_name_ok", "zone_from_bytes", "zone_from_tz", "zone_from_rule", "zone_from_localtime",
                         "local_data", "load", "sweep_dead", "embedded_zones"),
}
# the registrations by inclusion (tzdata.h: the built-in database;
# message_dates.h: txt::message_format's dates): an inline variable whose
# dynamic initialization runs in the program that includes the header, and
# reaches the library's objects of the database or of the localized
# formatting only then; defined in the library it would run in no program
KEEP = {
    "sgcl/time/tzdata.h": ("registration",),
    "sgcl/time/message_dates.h": ("message_date_registration",),
}
EXTRA_INCLUDES = {}
PARENT = {}
HIDDEN = {
    "sgcl/time/localized.h": (("DateFormatState", "_s"),),
}
# the generated headers whose data tables split (tools/table_split.py, called by
# tools/cldr_tables.py and tools/tz_tables.py), in the "data" form: an array of
# 2 KB of source or more declared SGCL_API extern const here, defined constinit
# in src/time/detail/<name>.cpp (windows_zones.h: tools/tz_tables.py writes its
# source itself, the lookup's body beside the table)
TABLE_HEADERS = (
    "src/time/detail/cldr_dates.h",
    "sgcl/time/detail/cldr_calendars.h",
    "sgcl/time/detail/tzdata_tables.h",
)
TABLE_FORM = {h: "data" for h in TABLE_HEADERS}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl[, "fields": its fields' offsets too]),
# the types whose layout the programs see (package C's EXC and value types)
LAYOUT_HANDLES = [
    ("sgcl/time/calendar.h", "time::calendar_date", "fields"),
    ("sgcl/time/cron.h", "time::cron"),
    ("sgcl/time/cron.h", "time::detail::CronFields", "fields"),
    ("sgcl/time/date.h", "time::date"),
    ("sgcl/time/date.h", "time::iso_week", "fields"),
    ("sgcl/time/datetime.h", "time::datetime"),
    ("sgcl/time/error.h", "time::error"),
    ("sgcl/time/layout.h", "time::layout"),
    ("sgcl/time/localized.h", "time::date_format"),
    ("sgcl/time/period.h", "time::period"),
    ("sgcl/time/period.h", "time::interval"),
    ("sgcl/time/stopwatch.h", "time::stopwatch"),
    ("sgcl/time/zone.h", "time::zone"),
    ("sgcl/time/zone.h", "time::detail::ZoneType", "fields"),
    ("sgcl/time/zone.h", "time::detail::ZoneRule", "fields"),
    ("sgcl/time/zone.h", "time::detail::ZoneData", "fields"),
]
