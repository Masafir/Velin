#pragma once
// Lecture XML minimale qui garde la position de chaque élément, pour corriger une fiche sans toucher au reste.
#include <string>
#include <string_view>
#include <vector>

namespace velin::xml {

struct Attr {
    std::string name; // sans préfixe
    std::string value;
};

struct Node {
    std::string name; // sans préfixe ; vide pour un morceau de texte
    std::string ns;   // adresse de l'espace de noms
    std::string text; // morceau de texte seulement
    std::vector<Attr> attrs;
    int parent = -1;
    int last = 0;             // dernier descendant : les nœuds sont dans l'ordre du document
    size_t begin = 0, end = 0; // étendue dans la source
    size_t innerEnd = 0;       // position de « </ », ou 0 si l'élément est fermé sur lui-même

    const std::string* Get(std::string_view attr) const;
    bool Is(std::string_view n) const {
        return name == n;
    }
};

struct Document {
    std::string source;
    std::vector<Node> nodes;

    int Find(std::string_view name) const; // premier élément de ce nom, ou -1
    std::string Text(int node) const;      // texte de tous les descendants
};

// Convertit d'abord l'UTF-16 en UTF-8. Lève Error si le document est mal formé.
Document Parse(std::string source);
std::string Escape(std::wstring_view text); // vers UTF-8, sans les caractères interdits en XML

struct Edit {
    size_t begin, end;
    std::string text;
};
std::string Splice(const std::string& source, std::vector<Edit> edits); // remplacements disjoints

} // namespace velin::xml
