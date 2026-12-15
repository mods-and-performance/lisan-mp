fx_version 'cerulean'
game 'common'
name 'lisan-business'
description 'VI:MP built-in businesses: passive income into a till, upgrades, laundering fronts, staff, stock (docs/BUSINESS.md)'
version '1.0.0'
lua54 'yes'

dependencies {
    'oxmysql',
    'lisan-property',
}

server_scripts {
    '@oxmysql/lib/MySQL.lua',
    'server/main.lua',
}

files {
    'businesses.json',
}
