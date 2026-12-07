#include "PS4RepositoryXML.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

static std::string Gzip(const std::string& xml)
{
  z_stream stream{};
  assert(deflateInit2(&stream, 1, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK);
  std::string output(deflateBound(&stream, xml.size()), '\0');
  stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(xml.data()));
  stream.avail_in = xml.size();
  stream.next_out = reinterpret_cast<Bytef*>(output.data());
  stream.avail_out = output.size();
  assert(deflate(&stream, Z_FINISH) == Z_STREAM_END);
  output.resize(stream.total_out);
  deflateEnd(&stream);
  return output;
}

static size_t Count(const std::string& input, bool gzip)
{
  size_t count = 0;
  PS4::RepositoryXML parser([&](const tinyxml2::XMLElement* addon)
  {
    assert(std::string(addon->Name()) == "addon");
    ++count;
  });
  parser.Parse(input, gzip);
  return count;
}

static void Reject(const std::string& input, bool gzip = false)
{
  bool rejected = false;
  try { Count(input, gzip); }
  catch (const std::exception&) { rejected = true; }
  assert(rejected);
}

int main(int argc, char** argv)
{
  if (argc == 2)
  {
    std::ifstream file(argv[1], std::ios::binary);
    assert(file);
    std::string input(std::istreambuf_iterator<char>{file}, {});
    std::cout << "Repository entries: " << Count(input, true) << '\n';
    return 0;
  }
  const std::string text = std::string(50000, 'a') + " & <decoded> żółć";
  const std::string xml = "<?xml version='1.0'?><addons><!-- addon in comment -->"
      "<addon id='test' name='A &amp; B'><requires>\n  <import addon='xbmc.python'/>\n</requires>"
      "<extension><summary>" + std::string(50000, 'a') +
      " &amp; &lt;decoded&gt; <![CDATA[żółć]]></summary></extension></addon>"
      "<ignored><addon id='not-top-level'/></ignored><addon id='second'/></addons>";
  for (bool gzip : {false, true})
  {
    std::vector<std::string> ids;
    PS4::RepositoryXML parser([&](const tinyxml2::XMLElement* addon)
    {
      ids.emplace_back(addon->Attribute("id"));
      if (ids.size() == 1)
      {
        assert(std::string(addon->Attribute("name")) == "A & B");
        assert(std::string(addon->FirstChildElement("extension")
                           ->FirstChildElement("summary")->GetText()) == text);
        assert(addon->FirstChildElement("requires")->FirstChildElement("import"));
        assert(addon->FirstChildElement("requires")->GetText() == nullptr);
      }
    });
    parser.Parse(gzip ? Gzip(xml) : xml, gzip);
    assert((ids == std::vector<std::string>{"test", "second"}));
  }
  assert(Count("<addons/>", false) == 0);
  Reject("");
  Reject("<wrong/>");
  Reject("<addons><addon/></addons><addons/>");
  Reject("<addons><addon></addons>");
  Reject("<!DOCTYPE addons [<!ENTITY x 'boom'>]><addons/>");
  Reject("<!DOCTYPE addons SYSTEM 'file:///etc/passwd'><addons/>");
  Reject("<addons><addon>" + std::string(4 * 1024 * 1024, 'x') + "</addon></addons>");
  auto gzip = Gzip(xml);
  Reject(gzip.substr(0, gzip.size() - 4), true);
  gzip[gzip.size() - 8] ^= 1; // corrupt CRC
  Reject(gzip, true);
  Reject(Gzip(xml) + "junk", true);
  std::string nested = "<addons><addon>";
  for (int i = 0; i < 65; ++i) nested += "<x>";
  Reject(nested);
  bool callbackException = false;
  try
  {
    PS4::RepositoryXML parser([](const tinyxml2::XMLElement*) { throw std::bad_alloc(); });
    parser.Parse("<addons><addon/></addons>", false);
  }
  catch (const std::bad_alloc&) { callbackException = true; }
  assert(callbackException);
  // Repeated entries must not accumulate XML nodes in the parser.
  std::string many = "<addons>";
  for (int i = 0; i < 10000; ++i)
    many += "<addon id='test'><extension><summary>example</summary></extension></addon>";
  many += "</addons>";
  assert(Count(Gzip(many), true) == 10000);
  std::cout << "PASS: plain/gzip indexes, entities, CDATA, chunk boundaries, limits, "
               "malformed input, CRC, callback allocation failure and 10000 entries\n";
}
