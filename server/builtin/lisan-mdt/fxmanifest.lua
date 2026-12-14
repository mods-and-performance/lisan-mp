fx_version 'cerulean'
game 'common'
name 'lisan-mdt'
description 'VI:MP built-in police mobile data terminal'
version '1.0.0'
lua54 'yes'

dependencies {
    'oxmysql',
    'lisan-jobs',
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
    'html/app.js',
}