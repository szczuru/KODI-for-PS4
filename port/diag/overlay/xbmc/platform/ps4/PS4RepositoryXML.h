/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <ps4repo-expat.h>
#include <tinyxml2.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <functional>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace PS4
{
// Repository indexes contain many translations and platform variants. Keep
// only one addon's DOM, never the expanded gzip or the entire document tree.
// The consumer must stage its results and commit them only after Parse succeeds.
class RepositoryXML
{
public:
  using Consumer = std::function<void(const tinyxml2::XMLElement*)>;
  explicit RepositoryXML(Consumer consume) : m_consume(std::move(consume))
  {
    m_parser = XML_ParserCreate(nullptr);
    if (!m_parser)
      throw std::bad_alloc();
    XML_SetUserData(m_parser, this);
    XML_SetElementHandler(m_parser, Start, End);
    XML_SetCharacterDataHandler(m_parser, Text);
    XML_SetStartDoctypeDeclHandler(m_parser, Doctype);
    XML_SetParamEntityParsing(m_parser, XML_PARAM_ENTITY_PARSING_NEVER);
  }
  ~RepositoryXML() { XML_ParserFree(m_parser); }
  RepositoryXML(const RepositoryXML&) = delete;
  RepositoryXML& operator=(const RepositoryXML&) = delete;

  void Parse(std::string_view input, bool gzip)
  {
    if (!gzip)
    {
      while (!input.empty())
      {
        const auto size = std::min(input.size(), CHUNK);
        Feed(input.data(), size, false);
        input.remove_prefix(size);
      }
    }
    else
    {
      z_stream stream{};
      if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK)
        throw std::runtime_error("cannot initialize repository gzip decoder");
      struct EndInflate
      {
        z_stream* stream;
        ~EndInflate() { inflateEnd(stream); }
      } cleanup{&stream};
      std::array<char, CHUNK> buffer{};
      int result = Z_OK;
      while (result != Z_STREAM_END)
      {
        if (stream.avail_in == 0 && !input.empty())
        {
          const auto size = std::min(input.size(), CHUNK);
          stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
          stream.avail_in = static_cast<uInt>(size);
          input.remove_prefix(size);
        }
        stream.next_out = reinterpret_cast<Bytef*>(buffer.data());
        stream.avail_out = static_cast<uInt>(buffer.size());
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END)
          throw std::runtime_error("invalid or truncated repository gzip");
        Feed(buffer.data(), buffer.size() - stream.avail_out, false);
      }
      if (stream.avail_in != 0 || !input.empty())
        throw std::runtime_error("unexpected data after repository gzip");
    }
    Feed(nullptr, 0, true);
  }

private:
  static constexpr size_t CHUNK = 16384;
  static constexpr size_t MAX_INDEX = 64 * 1024 * 1024;
  static constexpr size_t MAX_ADDON = 4 * 1024 * 1024;
  XML_Parser m_parser{};
  Consumer m_consume;
  tinyxml2::XMLDocument m_doc;
  tinyxml2::XMLElement* m_element{};
  std::exception_ptr m_error;
  size_t m_bytes{};
  size_t m_addonBytes{};
  unsigned m_depth{};

  void Feed(const char* data, size_t size, bool final)
  {
    if (size > MAX_INDEX - m_bytes)
      throw std::runtime_error("repository index exceeds 64 MiB");
    m_bytes += size;
    const auto result = XML_Parse(m_parser, data, static_cast<int>(size), final);
    if (m_error)
      std::rethrow_exception(m_error);
    if (result == XML_STATUS_ERROR)
      throw std::runtime_error(XML_ErrorString(XML_GetErrorCode(m_parser)));
  }

  void Count(size_t size)
  {
    if (size > MAX_ADDON - m_addonBytes)
      throw std::runtime_error("repository addon exceeds 4 MiB");
    m_addonBytes += size;
  }

  void DropIndentation()
  {
    auto* last = m_element ? m_element->LastChild() : nullptr;
    if (last && last->ToText() && std::strspn(last->Value(), " \t\r\n") ==
                                     std::strlen(last->Value()))
      m_element->DeleteChild(last);
  }

  // Never unwind C++ exceptions through Expat's C stack.
  template<class Function> static void Callback(void* context, Function function) noexcept
  {
    auto& self = *static_cast<RepositoryXML*>(context);
    if (self.m_error)
      return;
    try { function(self); }
    catch (...)
    {
      self.m_error = std::current_exception();
      XML_StopParser(self.m_parser, XML_FALSE);
    }
  }

  static void XMLCALL Start(void* context, const char* name, const char** attributes)
  {
    Callback(context, [&](RepositoryXML& self)
    {
      if (++self.m_depth > 64)
        throw std::runtime_error("repository XML nesting exceeds 64 levels");
      if (self.m_depth == 1 && std::strcmp(name, "addons") != 0)
        throw std::runtime_error("repository XML root must be addons");
      if (self.m_depth == 2 && std::strcmp(name, "addon") == 0)
      {
        self.m_doc.Clear();
        self.m_addonBytes = 0;
        self.m_element = self.m_doc.NewElement(name);
        self.m_doc.InsertEndChild(self.m_element);
      }
      else if (self.m_element)
      {
        // TinyXML2 skips indentation between child elements. Kodi uses a
        // null GetText() to decide whether to descend into extension dirs.
        self.DropIndentation();
        auto* child = self.m_doc.NewElement(name);
        self.m_element->InsertEndChild(child);
        self.m_element = child;
      }
      if (self.m_element)
      {
        self.Count(std::strlen(name) + 128);
        for (auto attr = attributes; *attr; attr += 2)
        {
          self.Count(std::strlen(attr[0]) + std::strlen(attr[1]) + 64);
          self.m_element->SetAttribute(attr[0], attr[1]);
        }
      }
    });
  }

  static void XMLCALL End(void* context, const char*)
  {
    Callback(context, [](RepositoryXML& self)
    {
      if (self.m_element)
      {
        self.DropIndentation();
        if (self.m_depth == 2)
        {
          self.m_consume(self.m_doc.RootElement());
          self.m_element = nullptr;
          self.m_doc.Clear();
        }
        else
          self.m_element = self.m_element->Parent()->ToElement();
      }
      --self.m_depth;
    });
  }

  static void XMLCALL Text(void* context, const char* text, int length)
  {
    Callback(context, [&](RepositoryXML& self)
    {
      if (!self.m_element || !length)
        return;
      self.Count(static_cast<size_t>(length));
      // Expat splits entities/CDATA and chunk boundaries into separate calls.
      // Coalesce text so TinyXML2's GetText() sees the complete value.
      auto* last = self.m_element->LastChild();
      std::string value;
      if (last && last->ToText())
        value = last->Value();
      value.append(text, static_cast<size_t>(length));
      if (last && last->ToText())
        last->SetValue(value.c_str());
      else
        self.m_element->InsertEndChild(self.m_doc.NewText(value.c_str()));
    });
  }

  static void XMLCALL Doctype(void* context, const char*, const char*, const char*, int)
  {
    Callback(context, [](RepositoryXML&)
    {
      throw std::runtime_error("repository XML must not contain a DTD");
    });
  }
};
} // namespace PS4
