// SPDX-License-Identifier: GPL-3.0-or-later
// { city, country, rule in the POSIX form }: used by the desktop (zones.c) and by Micro Java
#define CET "CET-1CEST,M3.5.0,M10.5.0/3"
#define EET "EET-2EEST,M3.5.0/3,M10.5.0/4"
#define US  ",M3.2.0,M11.1.0"
#define ZONES                                                                                                          \
    { "UTC", "World", "UTC0" }, { "Abidjan", "Ivory Coast", "GMT0" }, { "Abu Dhabi", "Emirates", "<+04>-4" },          \
        { "Accra", "Ghana", "GMT0" }, { "Addis Ababa", "Ethiopia", "EAT-3" },                                          \
        { "Adelaide", "Australia", "ACST-9:30ACDT,M10.1.0,M4.1.0/3" }, { "Algiers", "Algeria", "CET-1" },              \
        { "Almaty", "Kazakhstan", "<+05>-5" }, { "Amsterdam", "Netherlands", CET },                                    \
        { "Anchorage", "Alaska", "AKST9AKDT" US }, { "Athens", "Greece", EET },                                        \
        { "Auckland", "New Zealand", "NZST-12NZDT,M9.5.0,M4.1.0/3" },                                                  \
        { "Azores", "Portugal", "<-01>1<+00>,M3.5.0/0,M10.5.0/1" }, { "Baghdad", "Iraq", "<+03>-3" },                  \
        { "Baku", "Azerbaijan", "<+04>-4" }, { "Bangkok", "Thailand", "<+07>-7" }, { "Beijing", "China", "CST-8" },    \
        { "Beirut", "Lebanon", "EET-2EEST,M3.5.0/0,M10.5.0/0" }, { "Belgrade", "Serbia", CET },                        \
        { "Bengaluru", "India", "IST-5:30" }, { "Berlin", "Germany", CET }, { "Bogotá", "Colombia", "<-05>5" },        \
        { "Brisbane", "Australia", "AEST-10" }, { "Brussels", "Belgium", CET }, { "Bucharest", "Romania", EET },       \
        { "Budapest", "Hungary", CET }, { "Buenos Aires", "Argentina", "<-03>3" },                                     \
        { "Cairo", "Egypt", "EET-2EEST,M4.5.5/0,M10.5.4/24" }, { "Cape Town", "South Africa", "SAST-2" },              \
        { "Caracas", "Venezuela", "<-04>4" }, { "Casablanca", "Morocco", "<+01>-1" },                                  \
        { "Chennai", "India", "IST-5:30" }, { "Chicago", "USA", "CST6CDT" US },                                        \
        { "Colombo", "Sri Lanka", "<+0530>-5:30" }, { "Copenhagen", "Denmark", CET }, { "Dakar", "Senegal", "GMT0" },  \
        { "Dallas", "USA", "CST6CDT" US }, { "Darwin", "Australia", "ACST-9:30" }, { "Delhi", "India", "IST-5:30" },   \
        { "Denver", "USA", "MST7MDT" US }, { "Dhaka", "Bangladesh", "<+06>-6" }, { "Dubai", "Emirates", "<+04>-4" },   \
        { "Dublin", "Ireland", "GMT0IST,M3.5.0/1,M10.5.0" }, { "Fiji", "Pacific", "<+12>-12" },                        \
        { "Halifax", "Canada", "AST4ADT" US }, { "Hanoi", "Vietnam", "<+07>-7" },                                      \
        { "Havana", "Cuba", "CST5CDT,M3.2.0/0,M11.1.0/1" }, { "Helsinki", "Finland", EET },                            \
        { "Hong Kong", "China", "HKT-8" }, { "Honolulu", "Hawaii", "HST10" }, { "Hyderabad", "India", "IST-5:30" },    \
        { "Istanbul", "Türkiye", "<+03>-3" }, { "Jakarta", "Indonesia", "WIB-7" },                                     \
        { "Jerusalem", "Israel", "IST-2IDT,M3.4.4/26,M10.5.0" }, { "Johannesburg", "South Africa", "SAST-2" },         \
        { "Kabul", "Afghanistan", "<+0430>-4:30" }, { "Karachi", "Pakistan", "PKT-5" },                                \
        { "Kathmandu", "Nepal", "<+0545>-5:45" }, { "Kingston", "Jamaica", "EST5" },                                   \
        { "Kolkata", "India", "IST-5:30" }, { "Kuala Lumpur", "Malaysia", "<+08>-8" }, { "Kyiv", "Ukraine", EET },     \
        { "La Paz", "Bolivia", "<-04>4" }, { "Lagos", "Nigeria", "WAT-1" }, { "Lima", "Peru", "<-05>5" },              \
        { "Lisbon", "Portugal", "WET0WEST,M3.5.0/1,M10.5.0" },                                                         \
        { "London", "United Kingdom", "GMT0BST,M3.5.0/1,M10.5.0" }, { "Los Angeles", "USA", "PST8PDT" US },            \
        { "Madrid", "Spain", CET }, { "Manila", "Philippines", "PST-8" },                                              \
        { "Melbourne", "Australia", "AEST-10AEDT,M10.1.0,M4.1.0/3" }, { "Mexico City", "Mexico", "CST6" },             \
        { "Miami", "USA", "EST5EDT" US }, { "Minsk", "Belarus", "<+03>-3" }, { "Montevideo", "Uruguay", "<-03>3" },    \
        { "Moscow", "Russia", "MSK-3" }, { "Mumbai", "India", "IST-5:30" }, { "Nairobi", "Kenya", "EAT-3" },           \
        { "New York", "USA", "EST5EDT" US }, { "Nouméa", "New Caledonia", "<+11>-11" },                                \
        { "Novosibirsk", "Russia", "<+07>-7" }, { "Oslo", "Norway", CET }, { "Panama", "Panama", "EST5" },             \
        { "Paris", "France", CET }, { "Perth", "Australia", "AWST-8" }, { "Phoenix", "USA", "MST7" },                  \
        { "Prague", "Czechia", CET }, { "Quito", "Ecuador", "<-05>5" }, { "Reykjavík", "Iceland", "GMT0" },            \
        { "Riga", "Latvia", EET }, { "Riyadh", "Saudi Arabia", "<+03>-3" }, { "Rome", "Italy", CET },                  \
        { "San Francisco", "USA", "PST8PDT" US }, { "Santiago", "Chile", "<-04>4<-03>,M9.1.6/24,M4.1.6/24" },          \
        { "São Paulo", "Brazil", "<-03>3" }, { "Seattle", "USA", "PST8PDT" US }, { "Seoul", "South Korea", "KST-9" },  \
        { "Shanghai", "China", "CST-8" }, { "Singapore", "Singapore", "<+08>-8" }, { "Sofia", "Bulgaria", EET },       \
        { "St. John’s", "Canada", "NST3:30NDT" US }, { "Stockholm", "Sweden", CET },                                   \
        { "Sydney", "Australia", "AEST-10AEDT,M10.1.0,M4.1.0/3" }, { "Taipei", "Taiwan", "CST-8" },                    \
        { "Tashkent", "Uzbekistan", "<+05>-5" }, { "Tbilisi", "Georgia", "<+04>-4" },                                  \
        { "Tehran", "Iran", "<+0330>-3:30" }, { "Tokyo", "Japan", "JST-9" }, { "Tonga", "Pacific", "<+13>-13" },       \
        { "Toronto", "Canada", "EST5EDT" US }, { "Tunis", "Tunisia", "CET-1" },                                        \
        { "Vancouver", "Canada", "PST8PDT" US }, { "Vienna", "Austria", CET }, { "Vilnius", "Lithuania", EET },        \
        { "Vladivostok", "Russia", "<+10>-10" }, { "Warsaw", "Poland", CET }, { "Yangon", "Myanmar", "<+0630>-6:30" }, \
        { "Yerevan", "Armenia", "<+04>-4" }, { "Zagreb", "Croatia", CET }, { "Zürich", "Switzerland", CET },
