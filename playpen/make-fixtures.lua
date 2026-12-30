#!/usr/bin/env lua5.5
-- make-fixtures.lua: generate the writer-experiment fixtures.
--
-- Usage: lua playpen/make-fixtures.lua   (from any directory)
--
-- Writes writer-text.pdf (uncompressed streams) and writer-flate.pdf
-- (FlateDecode streams) next to this script. Both hold one 612x792
-- page with the literal text "tam-taos fixture" and a 2x2 DeviceRGB
-- image XObject /Im1, all red, placed at 200x100 points. Needs Lua 5.5
-- with the ffi module, as tools/make-timer.lua does, and the system zlib.

local home = os.getenv("HOME")
if home and home ~= "" then
    package.cpath = package.cpath .. ";" .. home .. "/.local/lib/lua/5.5/?.so"
end

local ffi = require("ffi")

ffi.cdef[[
unsigned long compressBound(unsigned long len);
int compress(unsigned char *dest, unsigned long *dest_len,
    const unsigned char *source, unsigned long source_len);
]]

local zlib = ffi.load("z")

local CONTENT = "BT /F1 24 Tf 72 720 Td (tam-taos fixture) Tj ET\n"
    .. "q 200 0 0 100 72 500 cm /Im1 Do Q\n"
local IMAGE = ("\xff\0\0"):rep(4) -- 2x2 pixels, all red

local function deflate(data)
    local bound = zlib.compressBound(#data)
    local buf = ffi.new("unsigned char[?]", bound)
    local len = ffi.new("unsigned long[1]", bound)
    local rc = zlib.compress(buf, len, data, #data)
    assert(rc == 0, "zlib compress failed")
    return ffi.string(buf, len[0])
end

local function stream(dict_extra, data, flate)
    local body = flate and deflate(data) or data
    local filter = flate and " /Filter /FlateDecode" or ""
    return "<< /Length " .. #body .. filter .. dict_extra .. " >>\nstream\n"
        .. body .. "\nendstream"
end

local function build(flate)
    local objects = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
            .. "/Resources << /Font << /F1 5 0 R >> "
            .. "/XObject << /Im1 6 0 R >> >> /Contents 4 0 R >>",
        stream("", CONTENT, flate),
        "<< /Type /Type1 /Subtype /Type1 /BaseFont /Helvetica >>",
        stream(" /Type /XObject /Subtype /Image /Width 2 /Height 2"
            .. " /ColorSpace /DeviceRGB /BitsPerComponent 8", IMAGE, flate),
    }
    local out = { "%PDF-1.4\n" }
    local xref = { "0000000000 65535 f \n" }
    local pos = #out[1]
    for i, object in ipairs(objects) do
        local chunk = i .. " 0 obj\n" .. object .. "\nendobj\n"
        xref[#xref + 1] = ("%010d 00000 n \n"):format(pos)
        out[#out + 1] = chunk
        pos = pos + #chunk
    end
    out[#out + 1] = ("xref\n0 %d\n%s"):format(#xref, table.concat(xref))
    out[#out + 1] = ("trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n")
        :format(#xref, pos)
    return table.concat(out)
end

local function write_file(path, data)
    local f = assert(io.open(path, "wb"))
    assert(f:write(data))
    assert(f:close())
    print("wrote " .. path)
end

local dir = (arg[0]:match("^(.*)/[^/]+$") or ".") .. "/"
write_file(dir .. "writer-text.pdf", build(false))
write_file(dir .. "writer-flate.pdf", build(true))
