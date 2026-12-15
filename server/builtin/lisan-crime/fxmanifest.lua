fx_version 'cerulean'
game 'common'
name 'lisan-crime'
description 'VI:MP Phase 4 crime core: property drug labs, gang turf, rotating black market, evidence, fines, and jail'
version '1.0.0'
lua54 'yes'

dependencies {
    'oxmysql',
}

client_script 'client/turf.lua'

server_scripts {
    '@oxmysql/lib/MySQL.lua',
    'server/main.lua',
    'server/wars.lua',
}

files {
    'data/turf.json',
    'data/blackmarket.json',
    'data/crime.json',
}
