# shop: three services and their system map

`orders` takes orders over HTTP and keeps the orders table. `billing` reads new orders and charges the
saved card through Stripe. `reports` reads orders and has a model write a weekly summary under `reports/`.

Each folder has a `vow.policy`. `orders/api.vow` holds the messages orders sends, and billing and reports
import it, so both ends of each call compile against one definition. `system.policy` says card data may
never reach a model. Draw it and check it:

```
vowc map orders billing reports -o map.html
```

The map is compiled from the policies and checked against the code, so the picture is what the services
can do, not what someone believes they do.
