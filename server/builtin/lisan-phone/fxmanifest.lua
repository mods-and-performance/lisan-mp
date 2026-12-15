fx_version 'cerulean'
game 'common'
name 'lisan-phone'
description 'VI:MP built-in phone with bank, messages and contacts'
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

ui_page 'html/index.html'

files {
    'html/index.html',
    'html/app.css',
    'html/nav.js',
    'html/app.js',
    'html/garage.js',
    'html/social.js',
}