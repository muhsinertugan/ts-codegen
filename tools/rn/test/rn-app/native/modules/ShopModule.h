#pragma once
// The C++ TurboModule of the RN compile-check fixture app: implements every
// method kind the typed base can have (plain, Promise, Promise<void>, callbacks,
// optional return).
#include <optional>
#include <string>

#include "NativeShop.typed.h"

namespace facebook::react
{
    class ShopModule : public NativeShopTyped
    {
    public:
        using NativeShopTyped::NativeShopTyped;

        models::Order echoOrder(jsi::Runtime &, models::Order order) override { return order; }
        AsyncPromise<models::Order> fetchOrder(jsi::Runtime &rt, std::string id) override
        {
            AsyncPromise<models::Order> promise(rt, jsInvoker_);
            models::Order order;
            order.id = std::move(id);
            promise.resolve(std::move(order));
            return promise;
        }
        AsyncPromise<std::nullptr_t> saveOrder(jsi::Runtime &rt, models::Order) override
        {
            AsyncPromise<std::nullptr_t> promise(rt, jsInvoker_);
            promise.resolve(nullptr);
            return promise;
        }
        void watchOrders(jsi::Runtime &, AsyncCallback<models::Order> onOrder, std::optional<AsyncCallback<>> onDone) override
        {
            onOrder.call(models::Order{});
            if (onDone)
                onDone->call();
        }
        std::optional<models::Order> lastOrder(jsi::Runtime &) override { return std::nullopt; }
    };
} // namespace facebook::react
