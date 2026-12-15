fx_version 'cerulean'
game 'common'
name 'lisan-social'
lua54 'yes'
dependencies { 'oxmysql', 'prompts' }
server_scripts {
    '@oxmysql/lib/MySQL.lua',
    'server/core.lua',
    'server/calls.lua',
    'server/community.lua',
    'server/trade.lua',
    'server/races.lua',
    'server/start.lua',
}
client_script 'client/main.lua'
