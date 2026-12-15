fx_version 'cerulean'
game 'common'
name 'lisan-furniture'
description 'Usable placed property furniture'
version '1.0.0'
lua54 'yes'

dependencies {
    'prompts',
    'lisan-emotes',
    'lisan-inventory',
    'lisan-property',
}

shared_scripts {
    'shared/config.lua',
}

server_scripts {
    'server/permissions.lua',
    'server/main.lua',
}

client_scripts {
    'client/main.lua',
}

ui_page 'html/index.html'

files {
    'html/index.html',
    'html/app.js',
    'html/app.css',
}