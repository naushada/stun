-- SIP client configuration for a device with no screen that must register by
-- itself and answer incoming calls (`sip-client -a serve`).
--
-- `-a control` (sip-device.lua) takes its login from the saved account file but
-- rejects incoming calls with 486; `-a serve` answers them but reads no account
-- file. This file joins the two: it takes sip-device.lua and puts in the login
-- saved there. No secret is kept here.
--
-- The addresses are built as the control mode builds them (the user name in
-- both `from` and `registrar`); with the user only in `from` the registrar
-- rejects the digest with 401.

local base = os.getenv("SIP_BASE_CONFIG") or "/usr/share/stun/config/sip-device.lua"
local config = dofile(base)

local saved = assert(config.account_file and config.account_file ~= "",
                     "no account_file in " .. base)
local ok, account = pcall(dofile, config.account_file)
assert(ok and type(account) == "table" and type(account.account) == "table",
       "no saved login in " .. config.account_file .. ": enrol or log in first")
local login = account.account
assert(login.username and login.username ~= "" and login.password and login.password ~= "",
       "the saved login has no user name or password")

local server = os.getenv("SIP_SERVER") -- host:port, as in sip-device.lua
local domain = server:match("^[^:]+")

config.username = login.username
config.password = login.password
config.from = "sip:" .. login.username .. "@" .. domain
config.registrar = "sip:" .. login.username .. "@" .. server
config.account_file = nil -- serve mode never writes it
return config
