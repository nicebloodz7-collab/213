#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/utils/random.hpp>
#include <bit>
#include <map>
#include <sstream>

using namespace geode::prelude;

constexpr float CELL = 30.f;
constexpr int SLOTS = 8;

// vecinos (bits): 1 arriba, 2 derecha, 4 abajo, 8 izquierda
using Cell = std::pair<int, int>;
// mascara -> variantes; cada variante es una lista de objetos relativos al bloque
using Template = std::map<int, std::vector<std::string>>;

static Cell cellOf(GameObject* o) {
    auto p = o->getPosition();
    return { (int)std::floor(p.x / CELL), (int)std::floor(p.y / CELL) };
}

static int maskOf(Cell c, std::map<Cell, GameObject*> const& blocks) {
    int m = 0;
    if (blocks.count({c.first, c.second + 1})) m |= 1;
    if (blocks.count({c.first + 1, c.second})) m |= 2;
    if (blocks.count({c.first, c.second - 1})) m |= 4;
    if (blocks.count({c.first - 1, c.second})) m |= 8;
    return m;
}

// suma (dx, dy) a las claves 2 (x) y 3 (y) del texto de un objeto
static std::string shift(std::string const& obj, float dx, float dy) {
    std::stringstream in(obj);
    std::string key, value, out;
    while (std::getline(in, key, ',') && std::getline(in, value, ',')) {
        if (key == "2" || key == "3") {
            float v = utils::numFromString<float>(value).unwrapOr(0.f);
            value = fmt::format("{}", v + (key == "2" ? dx : dy));
        }
        if (!out.empty()) out += ',';
        out += key + ',' + value;
    }
    return out;
}

// formato guardado: "mascara|obj;obj;\n" por variante
static std::string slotKey(int slot) { return fmt::format("template-{}", slot); }

static Template load(int slot) {
    Template t;
    std::stringstream in(Mod::get()->getSavedValue<std::string>(slotKey(slot)));
    std::string line;
    while (std::getline(in, line)) {
        auto bar = line.find('|');
        if (bar == std::string::npos) continue;
        auto mask = utils::numFromString<int>(line.substr(0, bar)).unwrapOr(0);
        t[mask].push_back(line.substr(bar + 1));
    }
    return t;
}

static void notify(std::string const& text) {
    Notification::create(text)->show();
}

static std::map<Cell, GameObject*> selectedBlocks(EditorUI* ui, std::vector<GameObject*>* others) {
    std::map<Cell, GameObject*> blocks;
    auto selected = ui->getSelectedObjects();
    if (!selected) return blocks;
    for (auto obj : CCArrayExt<GameObject*>(selected)) {
        if (obj->m_objectType == GameObjectType::Solid) blocks[cellOf(obj)] = obj;
        else if (others) others->push_back(obj);
    }
    return blocks;
}

static void capture(EditorUI* ui, int slot) {
    std::vector<GameObject*> deco;
    auto blocks = selectedBlocks(ui, &deco);
    if (blocks.empty() || deco.empty()) {
        return notify("Selecciona bloques solidos y su decoracion");
    }

    // cada decoracion pertenece al bloque mas cercano
    std::map<Cell, std::string> perBlock;
    for (auto obj : deco) {
        GameObject* best = nullptr;
        Cell bestCell;
        float bestDist = CELL * 2.f;
        for (auto const& [cell, block] : blocks) {
            float d = ccpDistance(obj->getPosition(), block->getPosition());
            if (d < bestDist) { best = block; bestCell = cell; bestDist = d; }
        }
        if (!best) continue;
        std::string s = obj->getSaveString(ui->m_editorLayer);
        perBlock[bestCell] += shift(s, -best->getPositionX(), -best->getPositionY()) + ";";
    }

    std::string out;
    for (auto const& [cell, objs] : perBlock) {
        out += fmt::format("{}|{}\n", maskOf(cell, blocks), objs);
    }
    Mod::get()->setSavedValue<std::string>(slotKey(slot), out);
    notify(fmt::format("Plantilla {} guardada ({} piezas)", slot + 1, perBlock.size()));
}

static void apply(EditorUI* ui, int slot) {
    auto tmpl = load(slot);
    if (tmpl.empty()) return notify("Esa plantilla esta vacia");
    auto blocks = selectedBlocks(ui, nullptr);
    if (blocks.empty()) return notify("Selecciona los bloques del layout");

    std::string all;
    for (auto const& [cell, block] : blocks) {
        int mask = maskOf(cell, blocks);
        // si no hay esa forma exacta, usa la mas parecida
        auto best = tmpl.begin();
        int bestDiff = 5;
        for (auto it = tmpl.begin(); it != tmpl.end(); ++it) {
            int diff = std::popcount((unsigned)(mask ^ it->first));
            if (diff < bestDiff) { best = it; bestDiff = diff; }
        }
        auto const& variants = best->second;
        std::stringstream in(variants[utils::random::generate<size_t>(0, variants.size())]);
        std::string obj;
        while (std::getline(in, obj, ';')) {
            all += shift(obj, block->getPositionX(), block->getPositionY()) + ";";
        }
    }

    auto editor = ui->m_editorLayer;
    auto created = editor->createObjectsFromString(all, true, true);
    if (!created || created->count() == 0) return;
    // un solo paso de deshacer para toda la decoracion
    editor->m_redoObjects->removeAllObjects();
    editor->addToUndoList(UndoObject::createWithArray(created, UndoCommand::Paste), false);
    ui->updateButtons();
    notify(fmt::format("{} objetos colocados", created->count()));
}

class DecoPopup : public Popup {
protected:
    EditorUI* m_ui = nullptr;
    int m_slot = 0;
    CCLabelBMFont* m_label = nullptr;

    bool init(EditorUI* ui) {
        if (!Popup::init(260.f, 180.f)) return false;
        m_ui = ui;
        m_slot = Mod::get()->getSavedValue<int>("slot", 0);
        this->setTitle("DecoKit");

        m_label = CCLabelBMFont::create("", "bigFont.fnt");
        m_mainLayer->addChildAtPosition(m_label, Anchor::Center, {0, 25});

        this->button("<", {-105, 25}, [this](auto) { this->move(-1); });
        this->button(">", {105, 25}, [this](auto) { this->move(1); });
        this->button("Guardar", {-55, -30}, [this](auto) {
            capture(m_ui, m_slot);
            this->refresh();
        });
        this->button("Aplicar", {55, -30}, [this](auto) {
            apply(m_ui, m_slot);
            this->onClose(nullptr);
        });
        this->refresh();
        return true;
    }

    void button(char const* text, CCPoint offset, geode::Function<void(CCMenuItemSpriteExtra*)> fn) {
        auto btn = CCMenuItemExt::createSpriteExtra(ButtonSprite::create(text), std::move(fn));
        m_buttonMenu->addChildAtPosition(btn, Anchor::Center, offset);
    }

    void move(int step) {
        m_slot = (m_slot + step + SLOTS) % SLOTS;
        Mod::get()->setSavedValue<int>("slot", m_slot);
        this->refresh();
    }

    void refresh() {
        auto text = fmt::format("Plantilla {}{}", m_slot + 1, load(m_slot).empty() ? " (vacia)" : "");
        m_label->setString(text.c_str());
        m_label->limitLabelWidth(160.f, .6f, .1f);
    }

public:
    static DecoPopup* create(EditorUI* ui) {
        auto ret = new DecoPopup();
        if (ret->init(ui)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(DecoEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;
        if (auto menu = this->getChildByID("undo-menu")) {
            auto spr = ButtonSprite::create("Deco");
            spr->setScale(.6f);
            auto btn = CCMenuItemExt::createSpriteExtra(spr, [this](auto) {
                DecoPopup::create(this)->show();
            });
            btn->setID("decokit-button"_spr);
            menu->addChild(btn);
            menu->updateLayout();
        }
        return true;
    }
};
