fx_version 'cerulean'
game 'common'
name 'lisan-jobs'
description 'VI:MP built-in jobs, duty and payroll'
version '1.0.0'
lua54 'yes'

dependencies {
    'oxmysql',
}

server_scripts {
    '@oxmysql/lib/MySQL.lua',
    'config.lua',
    'server/main.lua',
}