import type {TurboModule} from 'react-native';
import type {Order} from '../src/native-models/order';

// A module written in Kotlin/Swift: the typed adapters are generated for it.
export interface Spec extends TurboModule {
  echoOrder(order: Order): Order;
  fetchOrder(id: string): Promise<Order>;
  saveOrder(order: Order): Promise<void>;
  lastOrder(): Order | undefined;
}
