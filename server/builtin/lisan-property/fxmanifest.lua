fx_version 'cerulean'
game 'common'
name 'lisan-property'
description 'VI:MP built-in property: homes and garages to buy, rent or mortgage, one routing bucket each'
version '1.0.0'
lua54 'yes'

dependencies {
    'oxmysql',
}

server_scripts {
    '@oxmysql/lib/MySQL.lua',
    'server/house_custom.lua',
    'server/main.lua',
}

client_scripts {
    'client/house_custom.lua',
}

files {
    'properties.json',
}