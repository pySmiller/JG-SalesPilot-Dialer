// XML through MSXML 6, with XPath and the Word prefixes.
#include "act.h"

#include <shlwapi.h>

namespace Xml
{
    const wchar_t* W = L"http://schemas.openxmlformats.org/wordprocessingml/2006/main";
    const wchar_t* R = L"http://schemas.openxmlformats.org/officeDocument/2006/relationships";

    struct Bstr
    {
        BSTR b;
        explicit Bstr(const wchar_t* text) : b(SysAllocString(text)) {}
        ~Bstr() { SysFreeString(b); }
    };

    ComPtr<IXMLDOMDocument2> Load(const Bytes& bytes, bool keepSpace)
    {
        ComPtr<IXMLDOMDocument2> doc;
        Check(CoCreateInstance(CLSID_DOMDocument60, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&doc)), L"MSXML 6 is not available.");
        doc->put_async(VARIANT_FALSE);
        doc->put_validateOnParse(VARIANT_FALSE);
        doc->put_resolveExternals(VARIANT_FALSE);
        doc->put_preserveWhiteSpace(keepSpace ? VARIANT_TRUE : VARIANT_FALSE);
        Var language = Var::Str(L"XPath");
        Bstr languageName(L"SelectionLanguage");
        doc->setProperty(languageName.b, language.v);
        Var spaces = Var::Str(
            L"xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main' "
            L"xmlns:wp='http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing' "
            L"xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main' "
            L"xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'");
        Bstr spacesName(L"SelectionNamespaces");
        doc->setProperty(spacesName.b, spaces.v);

        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(bytes.empty() ? nullptr : bytes.data(), (UINT)bytes.size()));
        Var source;
        source.v.vt = VT_UNKNOWN;
        source.v.punkVal = stream.Get();
        stream->AddRef();
        VARIANT_BOOL loaded = VARIANT_FALSE;
        HRESULT hr = doc->load(source.v, &loaded);
        if (FAILED(hr) || loaded != VARIANT_TRUE)
        {
            ComPtr<IXMLDOMParseError> problem;
            BSTR reason = nullptr;
            wstring why = L"The XML could not be read.";
            if (SUCCEEDED(doc->get_parseError(&problem)) && problem && SUCCEEDED(problem->get_reason(&reason)) && reason)
                why = Trim(reason);
            SysFreeString(reason);
            throw Error(why, L"XmlException");
        }
        return doc;
    }

    Node One(const Node& node, const wchar_t* path)
    {
        Node found;
        if (!node) return found;
        Bstr query(path);
        if (FAILED(node->selectSingleNode(query.b, &found))) throw Error(wstring(L"Bad XPath: ") + path, L"XPathException");
        return found;
    }

    Node One(const ComPtr<IXMLDOMDocument2>& doc, const wchar_t* path)
    {
        Node node;
        doc.As(&node);
        return One(node, path);
    }

    static std::vector<Node> List(const ComPtr<IXMLDOMNodeList>& list)
    {
        std::vector<Node> nodes;
        if (!list) return nodes;
        long count = 0;
        list->get_length(&count);
        for (long i = 0; i < count; i++)
        {
            Node item;
            if (SUCCEEDED(list->get_item(i, &item)) && item) nodes.push_back(item);
        }
        return nodes;
    }

    std::vector<Node> All(const Node& node, const wchar_t* path)
    {
        if (!node) return {};
        ComPtr<IXMLDOMNodeList> list;
        Bstr query(path);
        if (FAILED(node->selectNodes(query.b, &list))) throw Error(wstring(L"Bad XPath: ") + path, L"XPathException");
        return List(list);
    }

    std::vector<Node> All(const ComPtr<IXMLDOMDocument2>& doc, const wchar_t* path)
    {
        Node node;
        doc.As(&node);
        return All(node, path);
    }

    std::vector<Node> Children(const Node& node)
    {
        if (!node) return {};
        ComPtr<IXMLDOMNodeList> list;
        node->get_childNodes(&list);
        return List(list);
    }

    Node Root(const ComPtr<IXMLDOMDocument2>& doc)
    {
        ComPtr<IXMLDOMElement> element;
        doc->get_documentElement(&element);
        Node node;
        if (element) element.As(&node);
        return node;
    }

    wstring LocalName(const Node& node)
    {
        if (!node) return L"";
        DOMNodeType type;
        node->get_nodeType(&type);
        if (type != NODE_ELEMENT && type != NODE_ATTRIBUTE) return L"";
        BSTR name = nullptr;
        node->get_baseName(&name);
        wstring text = name ? name : L"";
        SysFreeString(name);
        return text;
    }

    std::optional<wstring> Attr(const Node& node, const wchar_t* name, const wchar_t* space)
    {
        if (!node) return std::nullopt;
        ComPtr<IXMLDOMNamedNodeMap> attributes;
        if (FAILED(node->get_attributes(&attributes)) || !attributes) return std::nullopt;
        Node item;
        Bstr local(name), uri(space ? space : L"");
        if (attributes->getQualifiedItem(local.b, uri.b, &item) != S_OK || !item) return std::nullopt;
        return Value(item);
    }

    wstring Value(const Node& node)
    {
        if (!node) return L"";
        Var value;
        node->get_nodeValue(&value.v);
        return value.AsString();
    }

    wstring InnerText(const Node& node)
    {
        if (!node) return L"";
        DOMNodeType type;
        node->get_nodeType(&type);
        if (type == NODE_TEXT || type == NODE_CDATA_SECTION || type == NODE_ATTRIBUTE) return Value(node);
        wstring text;
        for (const Node& child : Children(node))
        {
            DOMNodeType kind;
            child->get_nodeType(&kind);
            if (kind == NODE_COMMENT || kind == NODE_PROCESSING_INSTRUCTION) continue;
            text += InnerText(child);
        }
        return text;
    }
}
