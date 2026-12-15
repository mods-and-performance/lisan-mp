fx_version 'cerulean'
game 'common'
name 'lisan-garages'
description 'VI:MP built-in garages and vehicles: owned garages with bays, a lot for unowned cars, dealership, customs, impound and insurance'
version '1.0.0'
lua54 'yes'

dependencies {
    'oxmysql',
}

server_scripts {
    '@oxmysql/lib/MySQL.lua',
    'server/main.lua',
}

client_script 'client/main.lua'

files {
    'garages.json',
    'dealership.json',
}
