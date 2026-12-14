fx_version 'cerulean'
game 'common'
name 'oxmysql'
description 'VI:MP built-in SQLite oxmysql compatibility layer'
version '1.0.0'
lua54 'yes'

provide 'oxmysql'

server_scripts {
    'server/main.lua',
}

files {
    'lib/MySQL.lua',
}