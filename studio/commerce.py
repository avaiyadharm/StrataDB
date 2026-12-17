"""Deterministic data for the disposable Studio warehouse demo."""

CATEGORIES = ("Audio", "Displays", "Input", "Office")
PRODUCTS = ("Headset", "Monitor", "Keyboard", "Desk lamp")
QUERIES = {
    "Product lookup": "SELECT id, item, quantity FROM inventory WHERE id = 102",
    "Stock range": "SELECT id, item, quantity FROM inventory WHERE id >= 101 AND id <= 105 ORDER BY id",
    "Warehouse totals": ("SELECT c.category, SUM(i.quantity) AS units\n"
                         "FROM inventory AS i JOIN categories AS c ON i.category_id = c.id\n"
                         "GROUP BY c.category HAVING SUM(i.quantity) > 10000\nORDER BY c.category"),
    "Stock scan": "SELECT COUNT(*) AS products FROM inventory WHERE quantity > 0",
}


def seed(db):
    db.begin()
    db.execute("CREATE TABLE categories (id BIGINT PRIMARY KEY, category VARCHAR(32))")
    db.execute("CREATE TABLE inventory (id BIGINT PRIMARY KEY, item VARCHAR(80), "
               "category_id BIGINT, quantity INTEGER)")
    for key, name in enumerate(CATEGORIES, 1):
        db.execute("INSERT INTO categories VALUES (?, ?)", (key, name))
    for key in range(1, 2049):
        category = (key - 1) % 4
        db.execute("INSERT INTO inventory VALUES (?, ?, ?, ?)",
                   (key, f"{PRODUCTS[category]} {key:04}", category + 1, (key * 17) % 101))
    db.commit()
    db.execute("ANALYZE inventory")
    db.execute("ANALYZE categories")
    db.begin()
    db.execute("UPDATE inventory SET quantity = 0 WHERE id = 102")
    db.rollback()
    if db.query(QUERIES["Product lookup"]) != [(102, "Monitor 0102", 17)]:
        raise RuntimeError("Inventory rollback failed")

EXPECTED = {
    "Product lookup": ([(102, "Monitor 0102", 17)], "index_lookup"),
    "Stock range": ([(101, "Headset 0101", 0), (102, "Monitor 0102", 17),
                     (103, "Keyboard 0103", 34), (104, "Desk lamp 0104", 51),
                     (105, "Headset 0105", 68)], "index_range"),
    "Warehouse totals": ([("Audio", 25585), ("Displays", 25502), ("Input", 25621),
                          ("Office", 25538)], "hash_join"),
    "Stock scan": ([(2028,)], "sequential_scan"),
}
