#!/usr/bin/env lua5.5
-- make-fixtures.lua: regenerate tests/fixtures/multi.pdf and long.pdf.
--
-- Usage: lua tests/make-fixtures.lua   (from any directory; Lua 5.5 only)
--
-- multi.pdf: three pages of different sizes, one known text line each:
--   page 1: 612x792 (letter portrait)   "tam-taos page one"
--   page 2: 792x612 (letter landscape)  "tam-taos page two"
--   page 3: 306x396 (half letter)       "tam-taos page three"
-- long.pdf: 24 pages of 612x792, "tam-taos long page N" on page N,
-- for continuous scrolling across many boundaries.
-- rotated.pdf: one 612x792 page with /Rotate 90 and a filled square
-- near one corner, to pin how Poppler folds a page's own rotation
-- into the reported size and the rendered image.
-- oversized.pdf: one 4000x5000pt page, for the tiling slice
-- (0.1.6): at any real zoom its rendered size exceeds one tile,
-- and at high zoom it exceeds the whole-page render bound.
-- thousand.pdf: 1,000 pages cycling the three multi.pdf sizes,
-- "tam-taos thousand page N" on page N, for the PH02 acceptance
-- checks (long stack, fast navigation, mixed sizes).
-- plain.pdf and password.pdf are not regenerated here.

local FONT = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"

-- A page's content: an optional filled rectangle {x, y, w, h} in
-- page points (PDF y grows upward), then one line of text at x, y.
local function text_stream(p)
    local body = ""
    if p.rect ~= nil then
        body = body .. ("0 g %d %d %d %d re f\n")
            :format(p.rect.x, p.rect.y, p.rect.w, p.rect.h)
    end
    body = body .. ("BT /F1 %d Tf %d %d Td (%s) Tj ET\n")
        :format(p.size, p.x, p.y, p.text)
    return ("<< /Length %d >>\nstream\n%sendstream"):format(#body, body)
end

-- Each page is { w, h, text, x, y, size, rotate?, rect? }. Objects are
-- numbered catalog, page tree, every page, every content stream, then
-- the shared font.
local function page_objects(pages)
    local n = #pages
    local font = 3 + 2 * n
    local kids, dicts, streams = {}, {}, {}
    for i, p in ipairs(pages) do
        kids[i] = ("%d 0 R"):format(2 + i)
        dicts[i] = ("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] "
            .. "/Contents %d 0 R /Resources << /Font << /F1 %d 0 R >> >> >>")
            :format(p.w, p.h, 2 + n + i, font)
        if p.rotate ~= nil then
            dicts[i] = dicts[i]:gsub("/Contents",
                ("/Rotate %d /Contents"):format(p.rotate))
        end
        streams[i] = text_stream(p)
    end
    local objects = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [%s] /Count %d >>")
            :format(table.concat(kids, " "), n),
    }
    table.move(dicts, 1, n, #objects + 1, objects)
    table.move(streams, 1, n, #objects + 1, objects)
    objects[#objects + 1] = FONT
    return objects
end

-- Number the objects and add the header, xref table and trailer.
local function build_pdf(objects)
    local out = { "%PDF-1.4\n" }
    local xref = { "0000000000 65535 f \n" }
    local pos = #out[1]
    for i, object in ipairs(objects) do
        local chunk = ("%d 0 obj\n%s\nendobj\n"):format(i, object)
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

local MULTI = {
    { w = 612, h = 792, text = "tam-taos page one", x = 72, y = 720, size = 24 },
    { w = 792, h = 612, text = "tam-taos page two", x = 72, y = 540, size = 24 },
    { w = 306, h = 396, text = "tam-taos page three", x = 36, y = 340, size = 18 },
}

local LONG = {}
for i = 1, 24 do
    LONG[i] = { w = 612, h = 792, text = "tam-taos long page " .. i,
        x = 72, y = 720, size = 24 }
end

local THOUSAND = {}
for i = 1, 1000 do
    local s = MULTI[(i - 1) % #MULTI + 1]
    THOUSAND[i] = { w = s.w, h = s.h,
        text = "tam-taos thousand page " .. i,
        x = s.x, y = s.y, size = s.size }
end

local dir = (arg[0]:match("^(.*)/[^/]+$") or ".") .. "/fixtures/"
-- 612x792 with /Rotate 90; the black square sits at page points
-- (72, 72), the bottom-left corner before the page's own rotation.
local ROTATED = {
    { w = 612, h = 792, text = "tam-taos rotated page", x = 72, y = 720,
        size = 24, rotate = 90, rect = { x = 72, y = 72, w = 36, h = 36 } },
}

local OVERSIZED = {
    { w = 4000, h = 5000, text = "tam-taos oversized page", x = 72, y = 4900,
        size = 72, rect = { x = 200, y = 200, w = 3600, h = 4600 } },
}

write_file(dir .. "multi.pdf", build_pdf(page_objects(MULTI)))
write_file(dir .. "long.pdf", build_pdf(page_objects(LONG)))
write_file(dir .. "rotated.pdf", build_pdf(page_objects(ROTATED)))
write_file(dir .. "oversized.pdf", build_pdf(page_objects(OVERSIZED)))
write_file(dir .. "thousand.pdf", build_pdf(page_objects(THOUSAND)))
