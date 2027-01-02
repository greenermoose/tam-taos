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
-- unicode.pdf: 2 pages with UTF-8/WinAnsi accented text and wrapped lines
--   for Unicode, multi-line and cross-page search tests.
-- notext.pdf: 1 page with graphics only (zero text operators), for
--   scanned / no-text feedback tests.
-- cropped.pdf: 1 page with /CropBox [36 72 576 720] and /Rotate 90, for
--   crop/rotation coordinate alignment tests.
-- links.pdf: 3 pages with /PageLabels, internal /GoTo link, named
--   destination link, external https URI link, and disabled /JavaScript link.
-- plain.pdf and password.pdf are not regenerated here.

local FONT = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"
local WINANSI_FONT = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>"

-- A page's content: an optional filled rectangle {x, y, w, h} in
-- page points (PDF y grows upward), then one or more lines of text.
local function text_stream(p)
    local body = ""
    if p.rect ~= nil then
        body = body .. ("%.2f %.2f %.2f rg %d %d %d %d re f\n")
            :format(p.rect.r or 0, p.rect.g or 0, p.rect.b or 0,
                    p.rect.x, p.rect.y, p.rect.w, p.rect.h)
    end
    if p.lines ~= nil then
        for _, line in ipairs(p.lines) do
            body = body .. ("0 0 0 rg BT /F1 %d Tf %d %d Td (%s) Tj ET\n")
                :format(line.size or p.size, line.x, line.y, line.text)
        end
    elseif p.text ~= nil then
        body = body .. ("0 0 0 rg BT /F1 %d Tf %d %d Td (%s) Tj ET\n")
            :format(p.size, p.x, p.y, p.text)
    end
    return ("<< /Length %d >>\nstream\n%sendstream"):format(#body, body)
end

-- Each page is { w, h, text?, lines?, x?, y?, size?, rotate?, crop?, rect? }.
-- Objects are numbered catalog, page tree, every page, every content stream,
-- then the shared font.
local function page_objects(pages, font_obj)
    local n = #pages
    local font = 3 + 2 * n
    local kids, dicts, streams = {}, {}, {}
    for i, p in ipairs(pages) do
        kids[i] = ("%d 0 R"):format(2 + i)
        local extra = ""
        if p.rotate ~= nil then
            extra = extra .. (" /Rotate %d"):format(p.rotate)
        end
        if p.crop ~= nil then
            extra = extra .. (" /CropBox [%d %d %d %d]")
                :format(p.crop[1], p.crop[2], p.crop[3], p.crop[4])
        end
        dicts[i] = ("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d]%s "
            .. "/Contents %d 0 R /Resources << /Font << /F1 %d 0 R >> >> >>")
            :format(p.w, p.h, extra, 2 + n + i, font)
        streams[i] = text_stream(p)
    end
    local objects = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [%s] /Count %d >>")
            :format(table.concat(kids, " "), n),
    }
    table.move(dicts, 1, n, #objects + 1, objects)
    table.move(streams, 1, n, #objects + 1, objects)
    objects[#objects + 1] = font_obj or FONT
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

local UNICODE = {
    {
        w = 612, h = 792, size = 18,
        lines = {
            { x = 72, y = 700, text = "Caf\\351 and na\\357ve notes" },
            { x = 72, y = 660, text = "wrapped search" },
            { x = 72, y = 636, text = "phrase across lines" },
        },
    },
    {
        w = 612, h = 792, size = 18,
        lines = {
            { x = 72, y = 700, text = "Second caf\\351 page" },
        },
    },
}

local NOTEXT = {
    { w = 612, h = 792, rect = { x = 72, y = 500, w = 200, h = 100, r = 0.2, g = 0.4, b = 0.8 } },
}

local CROPPED = {
    {
        w = 612, h = 792, rotate = 90, crop = { 36, 72, 576, 720 },
        text = "tam-taos cropped", x = 100, y = 600, size = 24,
    },
}

-- links.pdf: custom page labels ("i", "A-1", "A-2"), named destination
-- TargetThree -> page 3, and 4 link annotations on page 1.
local function build_links_pdf()
    local s1 = text_stream({
        size = 18,
        lines = {
            { x = 72, y = 700, text = "Go to page two" },
            { x = 72, y = 660, text = "Named dest" },
            { x = 72, y = 620, text = "External link" },
            { x = 72, y = 580, text = "JS link" },
        },
    })
    local s2 = text_stream({ size = 18, text = "Page two target", x = 72, y = 700 })
    local s3 = text_stream({ size = 18, text = "Page three target", x = 72, y = 700 })
    local objects = {
        -- 1: Catalog with PageLabels and Dests
        "<< /Type /Catalog /Pages 2 0 R "
            .. "/PageLabels << /Nums [ 0 << /S /r >> 1 << /S /D /P (A-) >> ] >> "
            .. "/Dests << /TargetThree [ 5 0 R /XYZ 72 700 0 ] >> >>",
        -- 2: Pages
        "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>",
        -- 3: Page 1 with 4 annotations
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
            .. "/Contents 6 0 R /Resources << /Font << /F1 9 0 R >> >> "
            .. "/Annots [10 0 R 11 0 R 12 0 R 13 0 R] >>",
        -- 4: Page 2
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
            .. "/Contents 7 0 R /Resources << /Font << /F1 9 0 R >> >> >>",
        -- 5: Page 3
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
            .. "/Contents 8 0 R /Resources << /Font << /F1 9 0 R >> >> >>",
        -- 6, 7, 8: Content streams
        s1, s2, s3,
        -- 9: Font
        FONT,
        -- 10: Internal GoTo page 2
        "<< /Type /Annot /Subtype /Link /Rect [72 695 240 720] "
            .. "/A << /S /GoTo /D [4 0 R /XYZ 72 700 0] >> >>",
        -- 11: Named GoTo TargetThree (page 3)
        "<< /Type /Annot /Subtype /Link /Rect [72 655 240 680] "
            .. "/A << /S /GoTo /D (TargetThree) >> >>",
        -- 12: External URI
        "<< /Type /Annot /Subtype /Link /Rect [72 615 240 640] "
            .. "/A << /S /URI /URI (https://example.org/taos) >> >>",
        -- 13: JavaScript action (must be disabled)
        "<< /Type /Annot /Subtype /Link /Rect [72 575 240 600] "
            .. "/A << /S /JavaScript /JS (app.alert\\('hi'\\)) >> >>",
    }
    return build_pdf(objects)
end

write_file(dir .. "multi.pdf", build_pdf(page_objects(MULTI)))
write_file(dir .. "long.pdf", build_pdf(page_objects(LONG)))
write_file(dir .. "rotated.pdf", build_pdf(page_objects(ROTATED)))
write_file(dir .. "oversized.pdf", build_pdf(page_objects(OVERSIZED)))
write_file(dir .. "thousand.pdf", build_pdf(page_objects(THOUSAND)))
write_file(dir .. "unicode.pdf", build_pdf(page_objects(UNICODE, WINANSI_FONT)))
write_file(dir .. "notext.pdf", build_pdf(page_objects(NOTEXT)))
write_file(dir .. "cropped.pdf", build_pdf(page_objects(CROPPED)))
write_file(dir .. "links.pdf", build_links_pdf())
